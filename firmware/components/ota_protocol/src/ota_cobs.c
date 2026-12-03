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

int ota_cobs_decode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_max, size_t *out_len)
{
    if (src == NULL || out_len == NULL || src_len == 0U || (dst == NULL && dst_max > 0U)) {
        return -1;
    }

    size_t read_idx = 0U;
    size_t write_idx = 0U;

    while (read_idx < src_len) {
        uint8_t code = src[read_idx++];
        if (code == 0U) {
            return -1;
        }

        size_t copy_len = (size_t)(code - 1U);
        if (copy_len > (src_len - read_idx)) {
            return -1;
        }

        for (size_t j = 0U; j < copy_len; j++) {
            uint8_t byte = src[read_idx++];
            if (byte == 0U) {
                return -1;
            }
            if (write_idx >= dst_max) {
                return -1;
            }
            dst[write_idx++] = byte;
        }

        if (code < 0xFFU && read_idx < src_len) {
            if (write_idx >= dst_max) {
                return -1;
            }
            dst[write_idx++] = 0x00U;
        }
    }

    *out_len = write_idx;
    return 0;
}
