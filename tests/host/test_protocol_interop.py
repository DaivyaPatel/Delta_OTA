import socket
import subprocess
import threading
from pathlib import Path

from hypothesis import given, strategies as st

from tools.protocol import (
    CrcError,
    MsgType,
    OtaFrame,
    ProtocolClient,
    ProtocolError,
    TcpTransport,
    Transport,
    cobs_decode,
    cobs_encode,
)


@given(st.binary(min_size=0, max_size=1024))
def test_python_cobs_roundtrip_hypothesis(data: bytes) -> None:
    encoded = cobs_encode(data)
    assert encoded.endswith(b"\x00")
    assert b"\x00" not in encoded[:-1]
    assert cobs_decode(encoded[:-1]) == data


def test_cross_language_c_client_to_python_server() -> None:
    client_bin = Path("tests/host/build/tcp_loopback_client.exe")
    if not client_bin.exists():
        client_bin = Path("tests/host/build/tcp_loopback_client")
    assert client_bin.exists(), "Build tests/host/build first"

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)
    port = srv.getsockname()[1]

    errors = []

    def serve() -> None:
        conn, _ = srv.accept()
        proto = ProtocolClient(TcpTransport(conn))
        try:
            for expected_seq in range(200):
                frame = proto.recv_frame(timeout_s=3.0)
                assert frame.msg_type == MsgType.PING
                assert frame.seq_num == expected_seq
                proto.send_frame(MsgType.PONG, frame.payload, seq_num=frame.seq_num)
        except Exception as exc:  # noqa: BLE001
            errors.append(exc)
        finally:
            proto.transport.close()
            srv.close()

    t = threading.Thread(target=serve, daemon=True)
    t.start()
    subprocess.run([str(client_bin), str(port), "200"], check=True)
    t.join(timeout=5.0)
    assert not errors


class FlakyMemoryTransport(Transport):
    """In-memory transport that drops or corrupts every 5th outgoing frame."""

    def __init__(self) -> None:
        self.tx_count = 0
        self.rx_queue: list[bytes] = []

    def read_frame_bytes(self, timeout_s: float) -> bytes:
        if not self.rx_queue:
            raise TimeoutError("empty")
        return self.rx_queue.pop(0)

    def write(self, data: bytes) -> None:
        self.tx_count += 1
        # Decode what client sent to build realistic device ACK/NACK
        raw = cobs_decode(data[:-1])
        frame = OtaFrame.decode_raw(raw)

        if self.tx_count % 5 == 0:
            # Simulate device sending CHUNK_NACK on corrupted chunk
            nack = OtaFrame(msg_type=MsgType.CHUNK_NACK, seq_num=frame.seq_num, payload=b"\x01")
            self.rx_queue.append(nack.encode_wire()[:-1])
        elif self.tx_count % 7 == 0:
            # Simulate wire bit-flip on ACK so client hits CrcError and retries
            ack_wire = bytearray(OtaFrame(msg_type=MsgType.CHUNK_ACK, seq_num=frame.seq_num).encode_wire()[:-1])
            ack_wire[2] ^= 0xFF
            # Ensure no accidental 0x00 in COBS body
            if ack_wire[2] == 0:
                ack_wire[2] = 0x01
            self.rx_queue.append(bytes(ack_wire))
        else:
            ack = OtaFrame(msg_type=MsgType.CHUNK_ACK, seq_num=frame.seq_num)
            self.rx_queue.append(ack.encode_wire()[:-1])


def test_send_and_wait_ack_retries_on_nack_and_crc() -> None:
    transport = FlakyMemoryTransport()
    client = ProtocolClient(transport)
    for i in range(100):
        reply = client.send_and_wait_ack(MsgType.PATCH_CHUNK, f"chunk-{i}".encode(), max_retries=5)
        assert reply.msg_type == MsgType.CHUNK_ACK
    assert transport.tx_count > 100
