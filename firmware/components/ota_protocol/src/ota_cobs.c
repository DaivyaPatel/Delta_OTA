#include "ota_cobs.h"

size_t ota_cobs_encode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_max)
{
    if (dst == NULL || (src == NULL && src_len > 0U)) {
        return 0U;
    }

    if (dst_max < 2U) {
        return 0U;
    }

    size_t code_idx = 0U;
    size_t write_idx = 1U;
    uint8_t code = 1U;

    for (size_t i = 0U; i < src_len; i++) {
        if (src[i] == 0U) {
            dst[code_idx] = code;
            if (write_idx >= dst_max) {
                return 0U;
            }
            code_idx = write_idx++;
            code = 1U;
        } else {
            if (write_idx >= dst_max) {
                return 0U;
            }
            dst[write_idx++] = src[i];
            code++;
            if (code == 0xFFU) {
                dst[code_idx] = code;
                if (write_idx >= dst_max) {
                    return 0U;
                }
                code_idx = write_idx++;
                code = 1U;
            }
        }
    }

    dst[code_idx] = code;
    if (write_idx >= dst_max) {
        return 0U;
    }
    dst[write_idx++] = 0x00U;
    return write_idx;
}
