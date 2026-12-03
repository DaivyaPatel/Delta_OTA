from __future__ import annotations

import random
from typing import Callable, Optional

from tools.protocol import MsgType, OtaFrame, Transport, cobs_decode, cobs_encode


class BitFlipTransport(Transport):
    """Wraps a real Transport to inject random single-bit flips into PATCH_CHUNK frames."""

    def __init__(
        self,
        inner: Transport,
        flip_prob: float = 0.25,
        seed: int = 1337,
        ensure_first_chunk_flip: bool = True,
    ) -> None:
        self.inner = inner
        self.flip_prob = flip_prob
        self.rng = random.Random(seed)
        self.ensure_first_chunk_flip = ensure_first_chunk_flip
        self.chunk_tx_count = 0
        self.injected_faults: list[tuple[int, int, int]] = []  # (chunk_idx, byte_idx, bit_idx)

    def read_frame_bytes(self, timeout_s: float) -> bytes:
        return self.inner.read_frame_bytes(timeout_s)

    def write(self, data: bytes) -> None:
        # Inspect COBS-encoded frame; only corrupt PATCH_CHUNK on first attempt
        if data.endswith(b"\x00") and len(data) > 2:
            try:
                raw = bytearray(cobs_decode(data[:-1]))
                frame = OtaFrame.decode_raw(bytes(raw))
                if frame.msg_type == MsgType.PATCH_CHUNK:
                    self.chunk_tx_count += 1
                    should_flip = (
                        (self.ensure_first_chunk_flip and self.chunk_tx_count == 1)
                        or (self.rng.random() < self.flip_prob)
                    )
                    # Only flip once per unique chunk sequence so retries succeed
                    if should_flip and self.chunk_tx_count % 2 == 1:
                        byte_idx = self.rng.randrange(0, len(raw))
                        bit_idx = self.rng.randrange(0, 8)
                        raw[byte_idx] ^= (1 << bit_idx)
                        self.injected_faults.append((self.chunk_tx_count, byte_idx, bit_idx))
                        data = cobs_encode(bytes(raw))
            except Exception:
                pass
        self.inner.write(data)

    def flush(self) -> None:
        self.inner.flush()

    def close(self) -> None:
        self.inner.close()


class MidFlashResetTransport(Transport):
    """Wraps SerialTransport to trigger hardware RTS reset when patch progress crosses threshold."""

    def __init__(
        self,
        inner: Transport,
        total_patch_size: int,
        reset_at_fraction: float,
        on_reset_triggered: Optional[Callable[[], None]] = None,
    ) -> None:
        self.inner = inner
        self.total_patch_size = total_patch_size
        self.threshold_bytes = int(total_patch_size * reset_at_fraction)
        self.on_reset_triggered = on_reset_triggered
        self.reset_fired = False

    def read_frame_bytes(self, timeout_s: float) -> bytes:
        return self.inner.read_frame_bytes(timeout_s)

    def write(self, data: bytes) -> None:
        if not self.reset_fired and data.endswith(b"\x00") and len(data) > 2:
            try:
                raw = cobs_decode(data[:-1])
                frame = OtaFrame.decode_raw(raw)
                if frame.msg_type == MsgType.PATCH_CHUNK and len(frame.payload) > 4:
                    import struct

                    (patch_off,) = struct.unpack("<I", frame.payload[:4])
                    if patch_off >= self.threshold_bytes:
                        # Let this chunk go through or reset right now!
                        self.inner.write(data)
                        self.inner.flush()
                        self.reset_fired = True
                        if hasattr(self.inner, "reset_target"):
                            self.inner.reset_target()
                        if self.on_reset_triggered:
                            self.on_reset_triggered()
                        raise ConnectionResetError(
                            f"Injected hardware reset at patch_offset={patch_off}/{self.total_patch_size}"
                        )
            except ConnectionResetError:
                raise
            except Exception:
                pass
        self.inner.write(data)

    def flush(self) -> None:
        self.inner.flush()

    def close(self) -> None:
        self.inner.close()
