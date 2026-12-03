from __future__ import annotations

WINDOW_BITS = 10
WINDOW_SIZE = 1 << WINDOW_BITS  # 1024
MIN_MATCH = 3
MAX_MATCH = 18  # 3 + 15


class _BitWriter:
    def __init__(self) -> None:
        self.buf = bytearray()
        self.acc = 0
        self.bits = 0

    def write_bits(self, val: int, nbits: int) -> None:
        self.acc = (self.acc << nbits) | (val & ((1 << nbits) - 1))
        self.bits += nbits
        while self.bits >= 8:
            self.bits -= 8
            self.buf.append((self.acc >> self.bits) & 0xFF)
            self.acc &= (1 << self.bits) - 1

    def finish(self) -> bytes:
        if self.bits > 0:
            # Pad with trailing 0-bits; decoder only reads complete tokens if exact length is tracked,
            # or wait: if remaining bits < 8, a trailing 0-bit starts DEC_READ_DIST_HI which needs 2+8+4=14 bits,
            # so decoder will NOT emit any spurious byte!
            self.buf.append((self.acc << (8 - self.bits)) & 0xFF)
        return bytes(self.buf)


def lzss_compress(data: bytes) -> bytes:
    """Compress bytes using 1024B-window LZSS matching sdelta_lzss.c."""
    bw = _BitWriter()
    n = len(data)
    i = 0
    while i < n:
        best_len = 0
        best_dist = 0
        win_start = max(0, i - WINDOW_SIZE)
        # Fast search: look for longest match of data[i:i+MAX_MATCH] in data[win_start:i]
        max_l = min(MAX_MATCH, n - i)
        if max_l >= MIN_MATCH:
            needle = data[i : i + MIN_MATCH]
            pos = data.rfind(needle, win_start, i)
            while pos != -1:
                l = MIN_MATCH
                while l < max_l and data[pos + l] == data[i + l]:
                    l += 1
                if l > best_len:
                    best_len = l
                    best_dist = (i - pos) - 1
                    if best_len == max_l:
                        break
                if pos == win_start:
                    break
                pos = data.rfind(needle, win_start, pos)

        if best_len >= MIN_MATCH:
            bw.write_bits(0, 1)
            bw.write_bits((best_dist >> 8) & 0x03, 2)
            bw.write_bits(best_dist & 0xFF, 8)
            bw.write_bits(best_len - MIN_MATCH, 4)
            i += best_len
        else:
            bw.write_bits(1, 1)
            bw.write_bits(data[i], 8)
            i += 1

    return bw.finish()
