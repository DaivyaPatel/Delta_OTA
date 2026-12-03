import os
import time
from pathlib import Path

import pytest

from tools.fault_injector import MidFlashResetTransport
from tools.ota_cli import flash_patch, send_hello
from tools.protocol import ProtocolClient, SerialTransport

COM_PORT = os.environ.get("DELTA_OTA_PORT", "COM25")
PATCH_PATH = Path("tests/host/build/hil_v2_to_v3_bulk.sdelta")


@pytest.mark.skipif(not PATCH_PATH.exists(), reason="HIL bulk resume patch not built")
def test_mid_flash_dtr_rts_resets_15_50_92_percent() -> None:
    patch_size = PATCH_PATH.stat().st_size
    assert patch_size > 10000, f"Expected >10KB patch for multi-cut test, got {patch_size}"

    last_resumed_off = 0

    for cut_frac in (0.15, 0.50, 0.92):
        ser = SerialTransport(COM_PORT, baudrate=921600, timeout=2.0)
        ser.drain()
        ser.write(b"\x00")
        ser.flush()
        time.sleep(0.05)
        ser.drain()

        injector = MidFlashResetTransport(ser, patch_size, reset_at_fraction=cut_frac)
        client = ProtocolClient(injector)
        try:
            with pytest.raises(ConnectionResetError):
                flash_patch(client, PATCH_PATH, chunk_size=512)
            assert injector.reset_fired
        finally:
            ser.close()

        # Wait for ESP32-S3 to reboot back into the previous healthy firmware
        time.sleep(1.5)
        ser_check = SerialTransport(COM_PORT, baudrate=921600, timeout=2.0)
        try:
            ser_check.drain()
            ser_check.write(b"\x00")
            ser_check.flush()
            info = send_hello(ProtocolClient(ser_check))
            assert info.state_name == "DOWNLOADING"
            assert info.committed_patch_offset > last_resumed_off, (
                f"Expected monotonic resume progress at {cut_frac:.0%}: "
                f"{info.committed_patch_offset} <= {last_resumed_off}"
            )
            last_resumed_off = info.committed_patch_offset
        finally:
            ser_check.close()

    # Final pass: complete the remaining bytes without reset
    ser_final = SerialTransport(COM_PORT, baudrate=921600, timeout=2.0)
    try:
        ser_final.drain()
        ser_final.write(b"\x00")
        ser_final.flush()
        client_final = ProtocolClient(ser_final)
        stats = flash_patch(client_final, PATCH_PATH, chunk_size=512)
        assert stats["resumed_from_patch_offset"] == last_resumed_off
        assert stats["bytes_transferred"] < patch_size
        assert stats["final_patch_offset"] == patch_size
    finally:
        ser_final.close()

    # Verify new image boots into PENDING_VERIFY and promotes to VALID
    time.sleep(2.0)
    ser_verify = SerialTransport(COM_PORT, baudrate=921600, timeout=2.0)
    try:
        ser_verify.drain()
        ser_verify.write(b"\x00")
        ser_verify.flush()
        c = ProtocolClient(ser_verify)
        info = send_hello(c)
        assert info.fw_version == "1.0.2-bulk"
        assert info.state_name == "PENDING_VERIFY"

        time.sleep(31.5)
        info_valid = send_hello(c)
        assert info_valid.fw_version == "1.0.2-bulk"
        assert info_valid.state_name == "VALID"
    finally:
        ser_verify.close()
