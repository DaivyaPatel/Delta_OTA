#include "ota_crc32.h"

uint32_t ota_crc32_update(uint32_t running_crc, const uint8_t *data, size_t len)
{
    if (data == NULL || len == 0U) {
        return running_crc;
    }

    uint32_t crc = ~running_crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (uint8_t bit = 0; bit < 8U; bit++) {
            uint32_t mask = -(crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}
