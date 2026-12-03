#ifndef OTA_COBS_H
#define OTA_COBS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Worst-case COBS encoded size including trailing 0x00 delimiter. */
#define OTA_COBS_MAX_ENCODED_SIZE(n) ((n) + ((n) / 254U) + 2U)

/**
 * @brief Encode a raw buffer using COBS and append a trailing 0x00 delimiter.
 *
 * @param src      Input buffer (may be NULL only if src_len == 0).
 * @param src_len  Input length in bytes.
 * @param dst      Output buffer.
 * @param dst_max  Capacity of output buffer in bytes.
 * @return Total bytes written to dst (including trailing 0x00), or 0 on error.
 */
size_t ota_cobs_encode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_max);

/**
 * @brief Decode a COBS-encoded buffer (excluding trailing 0x00 delimiter).
 *
 * @param src      COBS-encoded bytes (without trailing 0x00).
 * @param src_len  Number of encoded bytes.
 * @param dst      Decoded output buffer.
 * @param dst_max  Capacity of dst in bytes.
 * @param out_len  Receives decoded byte count on success.
 * @return 0 on success, -1 on malformed input or output buffer overflow.
 */
int ota_cobs_decode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_max, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* OTA_COBS_H */
