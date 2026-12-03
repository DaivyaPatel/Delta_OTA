import os
import time
from pathlib import Path

import pytest

from tools.delta_gen import generate_patch
from tools.ota_cli import fetch_crash_report, flash_patch, send_hello
from tools.protocol import ProtocolClient, ProtocolError, SerialTransport

COM_PORT = os.environ.get("DELTA_OTA_PORT", "COM25")
BASE_BIN = Path("tests/host/build/hil_v3_bulk.bin")
BUILD_DIR = Path("tests/host/build")


def _connect_when_healthy(expected_version: str, timeout_s: float = 45.0) -> tuple[SerialTransport, ProtocolClient]:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        ser = SerialTransport(COM_PORT, baudrate=921600, timeout=1.5)
        try:
            ser.drain()
            ser.write(b"\x00")
            ser.flush()
            time.sleep(0.05)
            ser.drain()
            client = ProtocolClient(ser)
            info = send_hello(client)
            if info.fw_version == expected_version:
                return ser, client
        except (ProtocolError, OSError):
            pass
        ser.close()
        time.sleep(1.0)
    raise TimeoutError(f"Device did not roll back to {expected_version} within {timeout_s}s")


@pytest.mark.skipif(not BASE_BIN.exists(), reason="HIL baseline binary not built")
def test_three_poison_images_rollback_and_telemetry() -> None:
    base_bytes = BASE_BIN.read_bytes()

    # Check initial rollback_count
    ser, client = _connect_when_healthy("1.0.2-bulk", timeout_s=10.0)
    try:
        initial_info = send_hello(client)
        base_rollbacks = initial_info.rollback_count
    finally:
        ser.close()

    poison_cases = [
        ("POISON_NULL_DEREF", 12.0),
        ("POISON_WDT_HANG", 35.0),
        ("POISON_HEAP_LEAK", 12.0),
    ]

    for idx, (poison_name, wait_timeout) in enumerate(poison_cases, start=1):
        poison_bin = BUILD_DIR / f"{poison_name}.bin"
        poison_elf = BUILD_DIR / f"{poison_name}.elf"
        assert poison_bin.exists() and poison_elf.exists()

        patch_path = BUILD_DIR / f"bulk_to_{poison_name}.sdelta"
        patch_path.write_bytes(generate_patch(base_bytes, poison_bin.read_bytes()))

        ser, client = _connect_when_healthy("1.0.2-bulk", timeout_s=10.0)
        try:
            flash_patch(client, patch_path)
        finally:
            ser.close()

        # Wait for 3 failed boot attempts + automatic rollback to 1.0.2-bulk
        time.sleep(3.0)
        ser_rb, client_rb = _connect_when_healthy("1.0.2-bulk", timeout_s=wait_timeout)
        try:
            info = send_hello(client_rb)
            assert info.fw_version == "1.0.2-bulk"
            assert info.state_name == "ROLLBACK"
            assert info.rollback_count == base_rollbacks + idx
            assert (info.flags & 0x01) != 0, "Expected crash_pending flag after rollback"

            report = fetch_crash_report(client_rb, elf_path=poison_elf, ack=True)
            print(f"\n[{poison_name}] Crash Report:", report)

            assert report["rollback_count"] == base_rollbacks + idx
            if poison_name == "POISON_NULL_DEREF":
                assert report["has_coredump"] is True
                assert report["exc_vaddr"] == "0x00000000"
                joined = report["exc_pc_symbol"] + " " + " ".join(report["backtrace"])
                assert "poison_trigger_null_deref" in joined
            elif poison_name == "POISON_WDT_HANG":
                assert report["has_coredump"] is True
                assert report["reset_reason"] in ("ESP_RST_TASK_WDT", "ESP_RST_PANIC")
                joined = report["exc_pc_symbol"] + " " + " ".join(report["backtrace"])
                assert "poison_trigger_wdt_hang" in joined
            elif poison_name == "POISON_HEAP_LEAK":
                assert report["reset_reason"] in ("ESP_RST_SW", "ESP_RST_PANIC")

            # Confirm CRASH_ACK cleared ROLLBACK -> IDLE and crash_pending=False
            info_after = send_hello(client_rb)
            assert info_after.state_name == "IDLE"
            assert (info_after.flags & 0x01) == 0
        finally:
            ser_rb.close()
