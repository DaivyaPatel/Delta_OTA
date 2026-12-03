from __future__ import annotations

import shutil
import subprocess
import time
from pathlib import Path

from tools.delta_gen import generate_patch
from tools.fault_injector import MidFlashResetTransport
from tools.ota_cli import fetch_crash_report, flash_patch, send_hello
from tools.protocol import ProtocolClient, ProtocolError, SerialTransport


def measure_component_ram() -> dict[str, int]:
    """Measure actual .data + .bss static RAM of ota_delta and ota_engine from built archives."""
    size_exe = shutil.which("xtensa-esp32s3-elf-size")
    if not size_exe:
        for p in Path("C:/Espressif/tools/xtensa-esp-elf").rglob("xtensa-esp32s3-elf-size.exe"):
            size_exe = str(p)
            break
    result: dict[str, int] = {}
    if not size_exe:
        return result

    for name, arch in [
        ("ota_delta", Path("firmware/build/esp-idf/ota_delta/libota_delta.a")),
        ("ota_engine", Path("firmware/build/esp-idf/ota_engine/libota_engine.a")),
        ("ota_journal", Path("firmware/build/esp-idf/ota_journal/libota_journal.a")),
        ("ota_protocol", Path("firmware/build/esp-idf/ota_protocol/libota_protocol.a")),
    ]:
        if arch.exists():
            res = subprocess.run([size_exe, str(arch)], capture_output=True, text=True, check=True)
            total_ram = 0
            for line in res.stdout.splitlines()[1:]:
                parts = line.split()
                if len(parts) >= 3:
                    total_ram += int(parts[1]) + int(parts[2])  # data + bss
            result[name] = total_ram
    return result


def wait_for_version(port: str, expected_version: str, timeout_s: float = 45.0) -> tuple[SerialTransport, ProtocolClient]:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        ser = SerialTransport(port, baudrate=921600, timeout=1.5)
        try:
            ser.drain()
            ser.write(b"\x00")
            ser.flush()
            time.sleep(0.05)
            ser.drain()
            c = ProtocolClient(ser)
            info = send_hello(c)
            if info.fw_version == expected_version:
                return ser, c
        except (ProtocolError, OSError):
            pass
        ser.close()
        time.sleep(0.5)
    raise TimeoutError(f"Timed out waiting for {expected_version}")


def run_benchmarks(port: str = "COM25") -> str:
    build_dir = Path("tests/host/build")
    v1_bin = build_dir / "hil_v1.bin"
    v2_bin = build_dir / "hil_v2.bin"
    v3_bin = build_dir / "hil_v3_bulk.bin"
    poison_bin = build_dir / "POISON_NULL_DEREF.bin"
    poison_elf = build_dir / "POISON_NULL_DEREF.elf"

    # 1. Patch compression ratios
    p_minor = generate_patch(v1_bin.read_bytes(), v2_bin.read_bytes())
    p_shift = generate_patch(v2_bin.read_bytes(), v3_bin.read_bytes())
    minor_pct = 100.0 * (1.0 - len(p_minor) / v2_bin.stat().st_size)
    shift_pct = 100.0 * (1.0 - len(p_shift) / v3_bin.stat().st_size)

    # 2. Static RAM usage from compiled archives
    ram = measure_component_ram()

    # 3. Live UART delta transfer (v3_bulk -> v2_hil or v2 -> v3_bulk)
    p_v3_to_v2 = build_dir / "bench_v3_to_v2.sdelta"
    p_v3_to_v2.write_bytes(generate_patch(v3_bin.read_bytes(), v2_bin.read_bytes()))

    ser, client = wait_for_version(port, "1.0.2-bulk", timeout_s=15.0)
    try:
        delta_stats = flash_patch(client, p_v3_to_v2)
    finally:
        ser.close()

    # Wait 32s for 1.0.1 to promote to VALID
    time.sleep(2.0)
    ser, client = wait_for_version(port, "1.0.1", timeout_s=15.0)
    client.transport.close()
    time.sleep(31.5)

    # 4. 50% mid-flash reset resume overhead (1.0.1 -> 1.0.2-bulk)
    p_v2_to_v3 = build_dir / "bench_v2_to_v3.sdelta"
    p_v2_to_v3.write_bytes(p_shift)
    patch_sz = p_v2_to_v3.stat().st_size
    ser = SerialTransport(port, baudrate=921600, timeout=2.0)
    ser.drain()
    ser.write(b"\x00")
    ser.flush()
    injector = MidFlashResetTransport(ser, patch_sz, reset_at_fraction=0.50)
    try:
        try:
            flash_patch(ProtocolClient(injector), p_v2_to_v3, chunk_size=512)
        except ConnectionResetError:
            pass
    finally:
        ser.close()

    time.sleep(1.5)
    ser, client = wait_for_version(port, "1.0.1", timeout_s=15.0)
    try:
        resume_stats = flash_patch(client, p_v2_to_v3, chunk_size=512)
    finally:
        ser.close()

    time.sleep(2.0)
    ser, client = wait_for_version(port, "1.0.2-bulk", timeout_s=15.0)
    client.transport.close()
    time.sleep(31.5)

    # 5. Rollback recovery time (POISON_NULL_DEREF)
    p_poison = build_dir / "bench_poison.sdelta"
    p_poison.write_bytes(generate_patch(v3_bin.read_bytes(), poison_bin.read_bytes()))
    ser, client = wait_for_version(port, "1.0.2-bulk", timeout_s=15.0)
    try:
        flash_patch(client, p_poison)
    finally:
        ser.close()

    t_rb_start = time.monotonic()
    time.sleep(2.0)
    ser_rb, client_rb = wait_for_version(port, "1.0.2-bulk", timeout_s=30.0)
    rb_elapsed = time.monotonic() - t_rb_start
    try:
        fetch_crash_report(client_rb, elf_path=poison_elf, ack=True)
    finally:
        ser_rb.close()

    lines = [
        "| Metric | Measured Value |",
        "| :--- | :--- |",
        f"| Minor update patch (`v1.0.0 -> v1.0.1`) | **{len(p_minor):,} B** vs {v2_bin.stat().st_size:,} B (**{minor_pct:.1f}% reduction**) |",
        f"| Code-shifting update (`v1.0.1 -> v1.0.2-bulk`) | **{len(p_shift):,} B** vs {v3_bin.stat().st_size:,} B (**{shift_pct:.1f}% reduction**) |",
        f"| `ota_delta` static RAM (`.data` + `.bss`) | **{ram.get('ota_delta', 0):,} B** (budget: 16,384 B) |",
        f"| `ota_engine` static RAM (incl. `sdelta_ctx_t` + 4 KB verify buf) | **{ram.get('ota_engine', 0):,} B** |",
        f"| Delta transfer time (`24 KB` patch @ 921600 baud) | **{delta_stats['elapsed_s']:.2f} s** ({delta_stats['bytes_transferred']:,} B) |",
        f"| 50% mid-flash reset resume | Resumed at **{resume_stats['resumed_from_patch_offset']:,}/{patch_sz:,} B**, remaining **{resume_stats['bytes_transferred']:,} B** in **{resume_stats['elapsed_s']:.2f} s** |",
        f"| 3-strike poison rollback + coredump recovery time | **{rb_elapsed:.2f} s** |",
    ]
    return "\n".join(lines)


if __name__ == "__main__":
    print(run_benchmarks())
