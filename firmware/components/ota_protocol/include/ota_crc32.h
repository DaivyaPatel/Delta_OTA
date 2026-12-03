#ifndef OTA_CRC32_H
#define OTA_CRC32_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Streaming IEEE 802.3 CRC32 update.
 *
 * Matches Python's zlib.crc32(data, running_crc) directly:
 * pass running_crc = 0 for the initial chunk, then pass the
 * returned value into subsequent chunks.
 */
uint32_t ota_crc32_update(uint32_t running_crc, const uint8_t *data, size_t len);

/**
 * @brief One-shot IEEE 802.3 CRC32 over a single buffer.
 */
static inline uint32_t ota_crc32_calc(const uint8_t *data, size_t len)
{
    return ota_crc32_update(0U, data, len);
}

#ifdef __cplusplus
}
#endif

#endif /* OTA_CRC32_H */
