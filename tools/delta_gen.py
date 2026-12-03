from __future__ import annotations

import argparse
import hashlib
import struct
import zlib
from collections import defaultdict
from pathlib import Path

from tools.sdelta_lzss import lzss_compress

SDELTA_MAGIC = 0x544C4453  # "SDLT"
SDELTA_VERSION = 0x0001
SECTOR_SIZE = 4096

OP_COPY = 0x01
OP_ADD = 0x02
OP_INSERT = 0x03
OP_END = 0xFF

HEADER_FMT = "<IHHIIII"
BLOCK_HDR_FMT = "<HHBB"

ANCHOR_LEN = 16
ANCHOR_STEP = 4
MIN_COPY_LEN = 8


def _build_index(old_data: bytes) -> dict[bytes, list[int]]:
    idx: dict[bytes, list[int]] = defaultdict(list)
    limit = len(old_data) - ANCHOR_LEN + 1
    for off in range(0, limit, ANCHOR_STEP):
        key = old_data[off : off + ANCHOR_LEN]
        bucket = idx[key]
        if len(bucket) < 8:
            bucket.append(off)
    return idx


def _find_best_match(
    old_data: bytes,
    index: dict[bytes, list[int]],
    block: bytes,
    pos: int,
    hint_old: int,
) -> tuple[int, int]:
    """Return (old_offset, exact_match_len) for block[pos:], or (-1, 0)."""
    rem = len(block) - pos
    if rem < MIN_COPY_LEN:
        return (-1, 0)

    # Fast check at hint_old (handles 0-shift and constant-shift regions in O(1))
    best_off = -1
    best_len = 0
    if 0 <= hint_old <= len(old_data) - MIN_COPY_LEN:
        if old_data[hint_old : hint_old + MIN_COPY_LEN] == block[pos : pos + MIN_COPY_LEN]:
            l = MIN_COPY_LEN
            max_l = min(rem, len(old_data) - hint_old)
            while l < max_l and old_data[hint_old + l] == block[pos + l]:
                l += 1
            best_off = hint_old
            best_len = l
            if best_len >= 64:
                return (best_off, best_len)

    if rem >= ANCHOR_LEN:
        key = block[pos : pos + ANCHOR_LEN]
        for cand in index.get(key, ()):
            l = ANCHOR_LEN
            max_l = min(rem, len(old_data) - cand)
            while l < max_l and old_data[cand + l] == block[pos + l]:
                l += 1
            if l > best_len:
                best_len = l
                best_off = cand
                if best_len >= 128:
                    break

    return (best_off, best_len)


def _encode_block(
    old_data: bytes,
    index: dict[bytes, list[int]],
    block: bytes,
    block_start_off: int,
) -> bytes:
    """Encode a single <=4096B block into self-contained opcode stream."""
    ops = bytearray()
    pos = 0
    n = len(block)
    hint_old = block_start_off
    pending_lit = bytearray()

    def flush_lit() -> None:
        if pending_lit:
            ops.append(OP_INSERT)
            ops.extend(struct.pack("<H", len(pending_lit)))
            ops.extend(pending_lit)
            pending_lit.clear()

    while pos < n:
        match_off, match_len = _find_best_match(old_data, index, block, pos, hint_old)
        if match_len >= MIN_COPY_LEN:
            flush_lit()
            # Check if we can extend via OP_ADD over small instruction-offset shifts
            # Look ahead: if we have a small mismatch (<8 bytes) followed by >=8 matching bytes at same delta
            end_pos = pos + match_len
            end_old = match_off + match_len
            add_mode = False
            add_end_pos = end_pos

            while add_end_pos + 12 <= n and (end_old + (add_end_pos - pos)) + 12 <= len(old_data):
                # Count mismatches in next 16-byte window
                win = min(16, n - add_end_pos, len(old_data) - (end_old + (add_end_pos - end_pos)))
                if win < 8:
                    break
                cur_old = match_off + (add_end_pos - pos)
                eq = sum(1 for k in range(win) if block[add_end_pos + k] == old_data[cur_old + k])
                if eq >= win - 4 and eq < win:
                    add_mode = True
                    add_end_pos += win
                elif eq == win:
                    if add_mode:
                        add_end_pos += win
                    else:
                        break
                else:
                    break

            if add_mode and add_end_pos > end_pos:
                total_len = add_end_pos - pos
                diff = bytes((block[pos + k] - old_data[match_off + k]) & 0xFF for k in range(total_len))
                ops.append(OP_ADD)
                ops.extend(struct.pack("<IH", match_off, total_len))
                ops.extend(diff)
                pos = add_end_pos
                hint_old = match_off + total_len
            else:
                ops.append(OP_COPY)
                ops.extend(struct.pack("<IH", match_off, match_len))
                pos = end_pos
                hint_old = end_old
        else:
            # Also check if a short OP_ADD bridge (1..4 differing bytes from hint_old) reconnects to a match
            if (
                not pending_lit
                and 0 <= hint_old
                and pos + 12 <= n
                and hint_old + 12 <= len(old_data)
            ):
                eq = sum(1 for k in range(12) if block[pos + k] == old_data[hint_old + k])
                if eq >= 8:
                    # Emit OP_ADD for 12 bytes (further matches handled next iteration)
                    diff = bytes((block[pos + k] - old_data[hint_old + k]) & 0xFF for k in range(12))
                    ops.append(OP_ADD)
                    ops.extend(struct.pack("<IH", hint_old, 12))
                    ops.extend(diff)
                    pos += 12
                    hint_old += 12
                    continue

            pending_lit.append(block[pos])
            pos += 1
            hint_old += 1

    flush_lit()
    ops.append(OP_END)

    raw_ops = bytes(ops)
    comp_ops = lzss_compress(raw_ops)
    if len(comp_ops) < len(raw_ops):
        return struct.pack(BLOCK_HDR_FMT, n, len(comp_ops), 0x01, 0) + comp_ops
    return struct.pack(BLOCK_HDR_FMT, n, len(raw_ops), 0x00, 0) + raw_ops


def generate_patch(old_data: bytes, new_data: bytes) -> bytes:
    """Generate a sector-aligned SDELTA v1 patch from old_data -> new_data."""
    index = _build_index(old_data)
    old_crc = zlib.crc32(old_data) & 0xFFFFFFFF
    new_crc = zlib.crc32(new_data) & 0xFFFFFFFF

    out = bytearray(
        struct.pack(
            HEADER_FMT,
            SDELTA_MAGIC,
            SDELTA_VERSION,
            0x0001,
            len(old_data),
            old_crc,
            len(new_data),
            new_crc,
        )
    )

    for off in range(0, len(new_data), SECTOR_SIZE):
        block = new_data[off : off + SECTOR_SIZE]
        out.extend(_encode_block(old_data, index, block, off))

    return bytes(out)


def _lzss_decompress_py(comp: bytes, expected_min: int = 0) -> bytes:
    window = bytearray(1024)
    head = 0
    out = bytearray()
    bit_buf = 0
    bit_count = 0
    state = 0
    match_dist = 0

    def pull(nbits: int) -> int | None:
        nonlocal bit_buf, bit_count
        if bit_count < nbits:
            return None
        shift = bit_count - nbits
        val = (bit_buf >> shift) & ((1 << nbits) - 1)
        bit_count = shift
        bit_buf &= (1 << shift) - 1
        return val

    for b in comp:
        bit_buf = (bit_buf << 8) | b
        bit_count += 8
        while True:
            if state == 0:
                v = pull(1)
                if v is None:
                    break
                state = 1 if v == 1 else 2
            elif state == 1:
                v = pull(8)
                if v is None:
                    break
                window[head] = v
                head = (head + 1) & 1023
                out.append(v)
                state = 0
            elif state == 2:
                v = pull(2)
                if v is None:
                    break
                match_dist = v << 8
                state = 3
            elif state == 3:
                v = pull(8)
                if v is None:
                    break
                match_dist |= v
                state = 4
            elif state == 4:
                v = pull(4)
                if v is None:
                    break
                length = v + 3
                back = match_dist + 1
                for _ in range(length):
                    ch = window[(head - back) & 1023]
                    window[head] = ch
                    head = (head + 1) & 1023
                    out.append(ch)
                state = 0
    return bytes(out)


def apply_patch_py(old_data: bytes, patch: bytes) -> bytes:
    """Reference Python SDELTA v1 decoder for host verification."""
    hdr_sz = struct.calcsize(HEADER_FMT)
    magic, ver, _flags, old_sz, old_crc, new_sz, new_crc = struct.unpack(HEADER_FMT, patch[:hdr_sz])
    assert magic == SDELTA_MAGIC and ver == SDELTA_VERSION
    assert len(old_data) == old_sz and (zlib.crc32(old_data) & 0xFFFFFFFF) == old_crc

    pos = hdr_sz
    blk_hdr_sz = struct.calcsize(BLOCK_HDR_FMT)
    reconstructed = bytearray()

    while pos < len(patch):
        out_len, payload_len, bflags, _ = struct.unpack(BLOCK_HDR_FMT, patch[pos : pos + blk_hdr_sz])
        pos += blk_hdr_sz
        payload = patch[pos : pos + payload_len]
        pos += payload_len
        ops = _lzss_decompress_py(payload) if (bflags & 0x01) else payload

        op_i = 0
        block_out = bytearray()
        while op_i < len(ops):
            op = ops[op_i]
            op_i += 1
            if op == OP_END:
                break
            if op == OP_COPY:
                src_off, length = struct.unpack("<IH", ops[op_i : op_i + 6])
                op_i += 6
                block_out.extend(old_data[src_off : src_off + length])
            elif op == OP_ADD:
                src_off, length = struct.unpack("<IH", ops[op_i : op_i + 6])
                op_i += 6
                diff = ops[op_i : op_i + length]
                op_i += length
                for k in range(length):
                    block_out.append((old_data[src_off + k] + diff[k]) & 0xFF)
            elif op == OP_INSERT:
                (length,) = struct.unpack("<H", ops[op_i : op_i + 2])
                op_i += 2
                block_out.extend(ops[op_i : op_i + length])
                op_i += length
            else:
                raise ValueError(f"Unknown opcode 0x{op:02x}")
        assert len(block_out) == out_len
        reconstructed.extend(block_out)

    result = bytes(reconstructed)
    assert len(result) == new_sz
    assert (zlib.crc32(result) & 0xFFFFFFFF) == new_crc
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate SDELTA v1 differential firmware patch")
    parser.add_argument("old_bin", type=Path, help="Baseline firmware .bin")
    parser.add_argument("new_bin", type=Path, help="Target firmware .bin")
    parser.add_argument("out_patch", type=Path, help="Output .sdelta patch file")
    args = parser.parse_args()

    old_data = args.old_bin.read_bytes()
    new_data = args.new_bin.read_bytes()
    patch = generate_patch(old_data, new_data)
    reconstructed = apply_patch_py(old_data, patch)
    assert hashlib.sha256(reconstructed).digest() == hashlib.sha256(new_data).digest()

    args.out_patch.write_bytes(patch)
    ratio = 100.0 * (1.0 - len(patch) / len(new_data))
    print(
        f"Generated {args.out_patch}: {len(patch)} bytes "
        f"(vs {len(new_data)} bytes full, {ratio:.1f}% reduction)"
    )


if __name__ == "__main__":
    main()
