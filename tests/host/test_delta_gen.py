import hashlib
import os
import random

from tools.delta_gen import apply_patch_py, generate_patch


def test_delta_gen_shifted_firmware_achieves_high_compression() -> None:
    rng = random.Random(42)
    old = bytearray(rng.randbytes(64 * 1024))
    # Simulate inserting a 128-byte function in the middle + shifting 200 pointer/branch bytes by +0x80
    inserted = rng.randbytes(128)
    tail = bytearray(old[16384:])
    for i in range(0, len(tail), 256):
        tail[i] = (tail[i] + 0x80) & 0xFF
    new = bytes(old[:16384]) + inserted + bytes(tail)

    patch = generate_patch(bytes(old), new)
    reconstructed = apply_patch_py(bytes(old), patch)
    assert hashlib.sha256(reconstructed).digest() == hashlib.sha256(new).digest()

    reduction = 1.0 - (len(patch) / len(new))
    assert reduction >= 0.80, f"Expected >=80% reduction, got {reduction:.2%}"


def test_delta_gen_random_unrelated_and_non_sector_aligned_sizes() -> None:
    for new_len in [0, 1, 17, 4095, 4096, 4097, 10000]:
        old = os.urandom(8192)
        new = os.urandom(new_len)
        patch = generate_patch(old, new)
        reconstructed = apply_patch_py(old, patch)
        assert reconstructed == new
