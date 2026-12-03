from __future__ import annotations

import json
import shutil
import struct
import subprocess
import time
import zlib
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Optional

import click

from tools.delta_gen import HEADER_FMT as SDELTA_HDR_FMT
from tools.protocol import MsgType, ProtocolClient, SerialTransport, TcpTransport

STATE_NAMES = {
    0: "IDLE",
    1: "DOWNLOADING",
    2: "PENDING_VERIFY",
    3: "VALID",
    4: "ROLLBACK",
}


@dataclass
class DeviceHello:
    active_slot: int
    state: int
    flags: int
    boot_attempts: int
    committed_target_offset: int
    committed_patch_offset: int
    running_crc32: int
    rollback_count: int
    fw_version: str

    @property
    def slot_name(self) -> str:
        return "app_a" if self.active_slot == 0 else "app_b"

    @property
    def state_name(self) -> str:
        return STATE_NAMES.get(self.state, f"UNKNOWN({self.state})")


def _open_client(port: Optional[str], tcp: Optional[str], baud: int) -> ProtocolClient:
    if tcp:
        host, port_str = tcp.split(":", 1)
        return ProtocolClient(TcpTransport.connect(host, int(port_str)))
    if not port:
        raise click.UsageError("Provide either --port <COMx> or --tcp <host:port>")
    t = SerialTransport(port, baudrate=baud, timeout=2.0)
    time.sleep(0.1)
    t.drain()
    t.write(b"\x00")
    t.flush()
    time.sleep(0.05)
    t.drain()
    return ProtocolClient(t)


def send_hello(client: ProtocolClient) -> DeviceHello:
    reply = client.send_and_wait_ack(
        MsgType.HELLO,
        b"",
        expected_ack=MsgType.HELLO_ACK,
        timeout_s=2.0,
    )
    active_slot, state, flags, boot_attempts, tgt_off, patch_off, run_crc, rb_cnt = struct.unpack(
        "<BBBBIIII", reply.payload[:20]
    )
    fw_ver = reply.payload[20:36].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
    return DeviceHello(
        active_slot=active_slot,
        state=state,
        flags=flags,
        boot_attempts=boot_attempts,
        committed_target_offset=tgt_off,
        committed_patch_offset=patch_off,
        running_crc32=run_crc,
        rollback_count=rb_cnt,
        fw_version=fw_ver,
    )


def flash_patch(
    client: ProtocolClient,
    patch_path: Path,
    chunk_size: int = 1016,
    on_progress: Optional[callable] = None,
) -> dict:
    patch_bytes = patch_path.read_bytes()
    hdr_sz = struct.calcsize(SDELTA_HDR_FMT)
    _magic, _ver, _flags, _old_sz, _old_crc, target_size, target_crc = struct.unpack(
        SDELTA_HDR_FMT, patch_bytes[:hdr_sz]
    )
    patch_size = len(patch_bytes)
    patch_crc = zlib.crc32(patch_bytes) & 0xFFFFFFFF

    start_payload = struct.pack("<IIII", target_size, target_crc, patch_size, patch_crc)
    resume_reply = client.send_and_wait_ack(
        MsgType.OTA_START,
        start_payload,
        expected_ack=MsgType.OTA_RESUME_INFO,
        timeout_s=3.0,
    )
    resumed_target_off, resumed_patch_off, _resumed_crc = struct.unpack("<III", resume_reply.payload[:12])

    t0 = time.monotonic()
    off = resumed_patch_off
    bytes_sent = 0

    while off < patch_size:
        slice_data = patch_bytes[off : off + chunk_size]
        payload = struct.pack("<I", off) + slice_data
        client.send_and_wait_ack(
            MsgType.PATCH_CHUNK,
            payload,
            expected_ack=MsgType.CHUNK_ACK,
            max_retries=8,
            timeout_s=3.0,
        )
        off += len(slice_data)
        bytes_sent += len(slice_data)
        if on_progress:
            on_progress(off, patch_size)

    finish_reply = client.send_and_wait_ack(
        MsgType.OTA_FINISH,
        b"",
        expected_ack=MsgType.CHUNK_ACK,
        timeout_s=5.0,
    )
    final_patch_off, final_target_off = struct.unpack("<II", finish_reply.payload[:8])
    elapsed = max(0.001, time.monotonic() - t0)
    return {
        "resumed_from_patch_offset": resumed_patch_off,
        "resumed_from_target_offset": resumed_target_off,
        "bytes_transferred": bytes_sent,
        "patch_size": patch_size,
        "target_size": final_target_off,
        "final_patch_offset": final_patch_off,
        "elapsed_s": round(elapsed, 3),
        "rate_kbps": round((bytes_sent / 1024.0) / elapsed, 2),
    }


RESET_REASONS = {
    0: "ESP_RST_UNKNOWN",
    1: "ESP_RST_POWERON",
    2: "ESP_RST_EXT",
    3: "ESP_RST_SW",
    4: "ESP_RST_PANIC",
    5: "ESP_RST_INT_WDT",
    6: "ESP_RST_TASK_WDT",
    7: "ESP_RST_WDT",
    8: "ESP_RST_DEEPSLEEP",
    9: "ESP_RST_BROWNOUT",
}


def find_addr2line() -> Optional[str]:
    for name in ("xtensa-esp32s3-elf-addr2line", "xtensa-esp32-elf-addr2line"):
        found = shutil.which(name)
        if found:
            return found
    espressif_tools = Path("C:/Espressif/tools/xtensa-esp-elf")
    if espressif_tools.exists():
        for exe in espressif_tools.rglob("xtensa-esp32s3-elf-addr2line.exe"):
            return str(exe)
    return None


def symbolicate_addrs(elf_path: Optional[Path], addrs: list[int]) -> list[str]:
    if not elf_path or not elf_path.exists() or not addrs:
        return [f"0x{a:08x}" for a in addrs]
    tool = find_addr2line()
    if not tool:
        return [f"0x{a:08x}" for a in addrs]
    hex_addrs = [f"0x{a:08x}" for a in addrs]
    res = subprocess.run(
        [tool, "-pfiaC", "-e", str(elf_path), *hex_addrs],
        capture_output=True,
        text=True,
        check=False,
    )
    if res.returncode != 0:
        return hex_addrs
    lines = [line.strip() for line in res.stdout.splitlines() if line.strip()]
    return lines if len(lines) == len(addrs) else [res.stdout.strip()]


def fetch_crash_report(
    client: ProtocolClient,
    elf_path: Optional[Path] = None,
    ack: bool = True,
) -> dict:
    reply = client.send_and_wait_ack(
        MsgType.CRASH_REPORT,
        b"",
        expected_ack=MsgType.CRASH_REPORT,
        timeout_s=3.0,
    )
    if len(reply.payload) != 168:
        raise ValueError(f"Unexpected CRASH_REPORT payload length: {len(reply.payload)}")

    reset_reason, exc_pc, exc_cause, exc_vaddr = struct.unpack("<IIII", reply.payload[:16])
    failed_slot, bt_depth, has_coredump, _res = struct.unpack("<BBBB", reply.payload[16:20])
    (rollback_count,) = struct.unpack("<I", reply.payload[20:24])
    exc_task = reply.payload[24:40].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
    regs = list(struct.unpack("<16I", reply.payload[40:104]))
    bt_pcs = list(struct.unpack("<16I", reply.payload[104:168]))[:bt_depth]

    sym_pc = symbolicate_addrs(elf_path, [exc_pc])[0] if exc_pc else "0x00000000"
    sym_bt = symbolicate_addrs(elf_path, bt_pcs)

    report = {
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "reset_reason_code": reset_reason,
        "reset_reason": RESET_REASONS.get(reset_reason, f"RST_{reset_reason}"),
        "failed_slot": "app_a" if failed_slot == 0 else "app_b",
        "rollback_count": rollback_count,
        "has_coredump": bool(has_coredump),
        "exc_task": exc_task,
        "exc_pc": f"0x{exc_pc:08x}",
        "exc_pc_symbol": sym_pc,
        "exc_cause": exc_cause,
        "exc_vaddr": f"0x{exc_vaddr:08x}",
        "registers": {f"A{i}": f"0x{v:08x}" for i, v in enumerate(regs)},
        "backtrace": sym_bt,
    }

    if ack:
        client.send_and_wait_ack(
            MsgType.CRASH_ACK,
            b"",
            expected_ack=MsgType.CHUNK_ACK,
            timeout_s=3.0,
        )

    return report


@click.group()
def cli() -> None:
    """Fault-Tolerant Delta OTA Host CLI."""


@cli.command()
@click.option("--port", "-p", default=None, help="Serial port (e.g. COM25)")
@click.option("--baud", "-b", default=921600, show_default=True)
@click.option("--tcp", default=None, help="TCP endpoint host:port")
def status(port: Optional[str], baud: int, tcp: Optional[str]) -> None:
    """Query live device slot, firmware version, and journal state."""
    client = _open_client(port, tcp, baud)
    try:
        info = send_hello(client)
        click.echo(
            json.dumps(
                {
                    "active_slot": info.slot_name,
                    "fw_version": info.fw_version,
                    "state": info.state_name,
                    "boot_attempts": info.boot_attempts,
                    "committed_target_offset": info.committed_target_offset,
                    "committed_patch_offset": info.committed_patch_offset,
                    "rollback_count": info.rollback_count,
                    "crash_pending": bool(info.flags & 0x01),
                },
                indent=2,
            )
        )
    finally:
        client.transport.close()


@cli.command()
@click.argument("patch_file", type=click.Path(exists=True, path_type=Path))
@click.option("--port", "-p", default=None, help="Serial port (e.g. COM25)")
@click.option("--baud", "-b", default=921600, show_default=True)
@click.option("--tcp", default=None, help="TCP endpoint host:port")
def flash(patch_file: Path, port: Optional[str], baud: int, tcp: Optional[str]) -> None:
    """Stream an SDELTA v1 patch to the target device with automatic resume."""
    client = _open_client(port, tcp, baud)
    try:
        info = send_hello(client)
        click.echo(f"Connected: slot={info.slot_name} v{info.fw_version} state={info.state_name}")

        def progress(done: int, total: int) -> None:
            pct = 100.0 * done / total
            click.echo(f"\rStreaming patch: {done}/{total} bytes ({pct:.1f}%)", nl=False)

        stats = flash_patch(client, patch_file, on_progress=progress)
        click.echo("")
        click.echo(json.dumps(stats, indent=2))
    finally:
        client.transport.close()


@cli.command("crash-report")
@click.option("--port", "-p", default=None, help="Serial port (e.g. COM25)")
@click.option("--baud", "-b", default=921600, show_default=True)
@click.option("--tcp", default=None, help="TCP endpoint host:port")
@click.option("--elf", type=click.Path(exists=True, path_type=Path), default=None, help="Failed build .elf for addr2line")
@click.option("--no-ack", is_flag=True, help="Do not erase coredump after reading")
def crash_report(port: Optional[str], baud: int, tcp: Optional[str], elf: Optional[Path], no_ack: bool) -> None:
    """Fetch, symbolicate, and save post-rollback crash diagnostics."""
    client = _open_client(port, tcp, baud)
    try:
        report = fetch_crash_report(client, elf_path=elf, ack=not no_ack)
        out_dir = Path("crash_reports")
        out_dir.mkdir(exist_ok=True)
        out_file = out_dir / f"crash_{int(time.time())}.json"
        out_file.write_text(json.dumps(report, indent=2), encoding="utf-8")
        click.echo(json.dumps(report, indent=2))
        click.echo(f"Saved report to {out_file}")
    finally:
        client.transport.close()


if __name__ == "__main__":
    cli()
