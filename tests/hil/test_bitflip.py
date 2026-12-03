import os
import time
from pathlib import Path

import pytest

from tools.fault_injector import BitFlipTransport
from tools.ota_cli import flash_patch, send_hello
from tools.protocol import ProtocolClient, SerialTransport

COM_PORT = os.environ.get("DELTA_OTA_PORT", "COM25")
PATCH_PATH = Path("tests/host/build/hil_v1_to_v2.sdelta")


@pytest.mark.skipif(not PATCH_PATH.exists(), reason="HIL patch artifact not built")
def test_bitflip_injection_recovers_and_promotes() -> None:
    ser = SerialTransport(COM_PORT, baudrate=921600, timeout=2.0)
    ser.reset_target()
    time.sleep(0.8)
    ser.drain()
    ser.write(b"\x00")
    ser.flush()
    time.sleep(0.05)
    ser.drain()

    injector = BitFlipTransport(ser, flip_prob=0.5, ensure_first_chunk_flip=True)
    client = ProtocolClient(injector)
    try:
        info = send_hello(client)
        assert info.fw_version == "1.0.0"

        stats = flash_patch(client, PATCH_PATH)
        assert len(injector.injected_faults) >= 1
        assert stats["final_patch_offset"] == stats["patch_size"]
    finally:
        client.transport.close()

    # Wait for reboot into v1.0.1 and verify promotion after 30s health window
    time.sleep(2.0)
    ser2 = SerialTransport(COM_PORT, baudrate=921600, timeout=2.0)
    try:
        ser2.drain()
        ser2.write(b"\x00")
        ser2.flush()
        client2 = ProtocolClient(ser2)
        info_boot = send_hello(client2)
        assert info_boot.fw_version == "1.0.1"
        assert info_boot.state_name == "PENDING_VERIFY"

        time.sleep(31.5)
        info_valid = send_hello(client2)
        assert info_valid.fw_version == "1.0.1"
        assert info_valid.state_name == "VALID"
    finally:
        ser2.close()
