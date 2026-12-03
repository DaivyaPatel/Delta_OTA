from __future__ import annotations

import socket
import struct
import time
import zlib
from abc import ABC, abstractmethod
from dataclasses import dataclass
from enum import IntEnum
from typing import Optional

import serial

PROTO_VERSION = 0x01
MAX_PAYLOAD = 1024
HEADER_FMT = "<BBHH"
HEADER_SIZE = struct.calcsize(HEADER_FMT)
TRAILER_SIZE = 4


class MsgType(IntEnum):
    HELLO = 0x01
    HELLO_ACK = 0x02
    OTA_START = 0x03
    OTA_RESUME_INFO = 0x04
    PATCH_CHUNK = 0x05
    CHUNK_ACK = 0x06
    CHUNK_NACK = 0x07
    OTA_FINISH = 0x08
    CRASH_REPORT = 0x09
    CRASH_ACK = 0x0A
    PING = 0x0B
    PONG = 0x0C


class ProtocolError(Exception):
    """Base exception for wire framing and CRC errors."""


class CobsError(ProtocolError):
    """Malformed COBS frame."""


class CrcError(ProtocolError):
    """CRC32 mismatch on decoded frame."""


class FrameTimeoutError(ProtocolError):
    """Timed out waiting for frame delimiter."""


def cobs_encode(data: bytes) -> bytes:
    """Encode raw bytes using COBS and append trailing 0x00 delimiter."""
    out = bytearray([0])
    code_idx = 0
    code = 1
    for b in data:
        if b == 0:
            out[code_idx] = code
            code_idx = len(out)
            out.append(0)
            code = 1
        else:
            out.append(b)
            code += 1
            if code == 0xFF:
                out[code_idx] = code
                code_idx = len(out)
                out.append(0)
                code = 1
    out[code_idx] = code
    out.append(0)
    return bytes(out)


def cobs_decode(data: bytes) -> bytes:
    """Decode COBS bytes (excluding trailing 0x00 delimiter)."""
    if not data:
        raise CobsError("Empty COBS frame")
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        code = data[i]
        i += 1
        if code == 0:
            raise CobsError("Unexpected 0x00 inside COBS frame")
        copy_len = code - 1
        if i + copy_len > n:
            raise CobsError("Truncated COBS block")
        for _ in range(copy_len):
            b = data[i]
            if b == 0:
                raise CobsError("Unexpected 0x00 in COBS data")
            out.append(b)
            i += 1
        if code < 0xFF and i < n:
            out.append(0)
    return bytes(out)


@dataclass
class OtaFrame:
    msg_type: int
    seq_num: int
    payload: bytes = b""
    version: int = PROTO_VERSION

    def encode_wire(self) -> bytes:
        if len(self.payload) > MAX_PAYLOAD:
            raise ValueError(f"Payload too large: {len(self.payload)} > {MAX_PAYLOAD}")
        body = struct.pack(HEADER_FMT, self.version, self.msg_type, self.seq_num & 0xFFFF, len(self.payload)) + self.payload
        crc = zlib.crc32(body) & 0xFFFFFFFF
        return cobs_encode(body + struct.pack("<I", crc))

    @classmethod
    def decode_raw(cls, raw: bytes) -> OtaFrame:
        if len(raw) < HEADER_SIZE + TRAILER_SIZE:
            raise CobsError("Decoded frame shorter than header+CRC")
        body = raw[:-TRAILER_SIZE]
        (actual_crc,) = struct.unpack("<I", raw[-TRAILER_SIZE:])
        expected_crc = zlib.crc32(body) & 0xFFFFFFFF
        if actual_crc != expected_crc:
            raise CrcError(f"CRC mismatch: expected 0x{expected_crc:08x}, got 0x{actual_crc:08x}")
        version, msg_type, seq_num, payload_len = struct.unpack(HEADER_FMT, body[:HEADER_SIZE])
        if payload_len > MAX_PAYLOAD or len(body) != HEADER_SIZE + payload_len:
            raise ProtocolError("Invalid payload_len in frame header")
        if version != PROTO_VERSION:
            raise ProtocolError(f"Unsupported protocol version: {version}")
        return cls(
            version=version,
            msg_type=msg_type,
            seq_num=seq_num,
            payload=body[HEADER_SIZE:],
        )


class Transport(ABC):
    @abstractmethod
    def read_frame_bytes(self, timeout_s: float) -> bytes:
        """Read bytes up to (and excluding) the next 0x00 delimiter."""

    @abstractmethod
    def write(self, data: bytes) -> None:
        """Write raw bytes to the transport."""

    def flush(self) -> None:
        pass

    def close(self) -> None:
        pass


class SerialTransport(Transport):
    def __init__(self, port: str, baudrate: int = 921600, timeout: float = 2.0) -> None:
        self.ser = serial.Serial(port, baudrate=baudrate, timeout=timeout)

    def reset_target(self) -> None:
        """Pulse ESP32 EN/RST via RTS without asserting BOOT."""
        self.ser.dtr = False
        self.ser.rts = True
        time.sleep(0.1)
        self.ser.rts = False

    def drain(self) -> None:
        self.ser.reset_input_buffer()

    def read_frame_bytes(self, timeout_s: float) -> bytes:
        self.ser.timeout = timeout_s
        raw = self.ser.read_until(b"\x00")
        if not raw or not raw.endswith(b"\x00"):
            raise FrameTimeoutError("Timed out waiting for 0x00 delimiter on serial")
        return raw[:-1]

    def write(self, data: bytes) -> None:
        self.ser.write(data)

    def flush(self) -> None:
        self.ser.flush()

    def close(self) -> None:
        self.ser.close()


class TcpTransport(Transport):
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self._buf = bytearray()

    @classmethod
    def connect(cls, host: str, port: int, timeout_s: float = 5.0) -> TcpTransport:
        sock = socket.create_connection((host, port), timeout=timeout_s)
        return cls(sock)

    def read_frame_bytes(self, timeout_s: float) -> bytes:
        self.sock.settimeout(timeout_s)
        while True:
            idx = self._buf.find(b"\x00")
            if idx != -1:
                frame = bytes(self._buf[:idx])
                del self._buf[: idx + 1]
                return frame
            try:
                chunk = self.sock.recv(4096)
            except socket.timeout as exc:
                raise FrameTimeoutError("Timed out waiting for 0x00 delimiter on TCP") from exc
            if not chunk:
                raise ProtocolError("TCP connection closed")
            self._buf.extend(chunk)

    def write(self, data: bytes) -> None:
        self.sock.sendall(data)

    def close(self) -> None:
        self.sock.close()


class ProtocolClient:
    def __init__(self, transport: Transport) -> None:
        self.transport = transport
        self._seq = 0

    def next_seq(self) -> int:
        seq = self._seq
        self._seq = (self._seq + 1) & 0xFFFF
        return seq

    def send_frame(self, msg_type: int, payload: bytes = b"", seq_num: Optional[int] = None) -> int:
        seq = self.next_seq() if seq_num is None else (seq_num & 0xFFFF)
        wire = OtaFrame(msg_type=msg_type, seq_num=seq, payload=payload).encode_wire()
        self.transport.write(wire)
        self.transport.flush()
        return seq

    def recv_frame(self, timeout_s: float = 2.0) -> OtaFrame:
        deadline = time.monotonic() + timeout_s
        while True:
            remaining = max(0.05, deadline - time.monotonic())
            encoded = self.transport.read_frame_bytes(remaining)
            if not encoded:
                if time.monotonic() >= deadline:
                    raise FrameTimeoutError("Timed out waiting for non-empty frame")
                continue
            try:
                raw = cobs_decode(encoded)
            except CobsError:
                if time.monotonic() >= deadline:
                    raise
                continue
            if len(raw) < HEADER_SIZE + TRAILER_SIZE:
                if time.monotonic() >= deadline:
                    raise CobsError("Short garbage frame")
                continue
            return OtaFrame.decode_raw(raw)

    def send_and_wait_ack(
        self,
        msg_type: int,
        payload: bytes,
        expected_ack: int = MsgType.CHUNK_ACK,
        nack_type: int = MsgType.CHUNK_NACK,
        max_retries: int = 5,
        timeout_s: float = 2.0,
    ) -> OtaFrame:
        """Send a frame and wait for matching ACK, retrying on NACK, CRC error, or timeout."""
        seq = self.next_seq()
        last_err: Optional[Exception] = None
        for attempt in range(max_retries):
            try:
                self.send_frame(msg_type, payload, seq_num=seq)
                reply = self.recv_frame(timeout_s=timeout_s)
                if reply.msg_type == expected_ack and reply.seq_num == seq:
                    return reply
                if reply.msg_type == nack_type:
                    last_err = ProtocolError(f"Received NACK (attempt {attempt + 1}/{max_retries})")
                    continue
                last_err = ProtocolError(f"Unexpected reply msg_type=0x{reply.msg_type:02x} seq={reply.seq_num}")
            except (CrcError, CobsError, FrameTimeoutError) as exc:
                last_err = exc
        raise ProtocolError(f"Failed after {max_retries} retries: {last_err}")
