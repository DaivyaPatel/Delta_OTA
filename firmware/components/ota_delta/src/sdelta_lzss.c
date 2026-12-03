#include <string.h>
#include "sdelta_lzss.h"

enum {
    DEC_READ_FLAG = 0,
    DEC_READ_LITERAL,
    DEC_READ_DIST_HI,
    DEC_READ_DIST_LO,
    DEC_READ_LEN,
};

void sdelta_lzss_dec_init(sdelta_lzss_dec_t *dec)
{
    memset(dec, 0, sizeof(*dec));
}

static int pull_bits(sdelta_lzss_dec_t *dec, uint8_t nbits, uint16_t *out)
{
    if (dec->bit_count < nbits) {
        return 0;
    }
    uint32_t shift = (uint32_t)(dec->bit_count - nbits);
    *out = (uint16_t)((dec->bit_buf >> shift) & ((1U << nbits) - 1U));
    dec->bit_count = (uint8_t)shift;
    dec->bit_buf &= (1U << shift) - 1U;
    return 1;
}

static int emit_window_byte(sdelta_lzss_dec_t *dec, uint8_t b, sdelta_emit_byte_fn emit_cb, void *cb_ctx)
{
    dec->window[dec->head] = b;
    dec->head = (uint16_t)((dec->head + 1U) & (SDELTA_LZSS_WINDOW_SIZE - 1U));
    return emit_cb(cb_ctx, b);
}

int sdelta_lzss_dec_feed(sdelta_lzss_dec_t *dec,
                         const uint8_t *in,
                         size_t in_len,
                         sdelta_emit_byte_fn emit_cb,
                         void *cb_ctx)
{
    if (dec == NULL || emit_cb == NULL || (in == NULL && in_len > 0U)) {
        return -1;
    }

    for (size_t i = 0U; i < in_len; i++) {
        dec->bit_buf = (dec->bit_buf << 8U) | (uint32_t)in[i];
        dec->bit_count = (uint8_t)(dec->bit_count + 8U);

        for (;;) {
            uint16_t val = 0U;
            if (dec->state == DEC_READ_FLAG) {
                if (!pull_bits(dec, 1U, &val)) {
                    break;
                }
                dec->state = (val == 1U) ? DEC_READ_LITERAL : DEC_READ_DIST_HI;
            } else if (dec->state == DEC_READ_LITERAL) {
                if (!pull_bits(dec, 8U, &val)) {
                    break;
                }
                if (emit_window_byte(dec, (uint8_t)val, emit_cb, cb_ctx) != 0) {
                    return -1;
                }
                dec->state = DEC_READ_FLAG;
            } else if (dec->state == DEC_READ_DIST_HI) {
                if (!pull_bits(dec, 2U, &val)) {
                    break;
                }
                dec->match_dist = (uint16_t)(val << 8U);
                dec->state = DEC_READ_DIST_LO;
            } else if (dec->state == DEC_READ_DIST_LO) {
                if (!pull_bits(dec, 8U, &val)) {
                    break;
                }
                dec->match_dist |= val;
                dec->state = DEC_READ_LEN;
            } else if (dec->state == DEC_READ_LEN) {
                if (!pull_bits(dec, 4U, &val)) {
                    break;
                }
                uint16_t len = (uint16_t)(val + SDELTA_LZSS_MIN_MATCH);
                uint16_t back = (uint16_t)(dec->match_dist + 1U);
                for (uint16_t k = 0U; k < len; k++) {
                    uint16_t idx = (uint16_t)((dec->head - back) & (SDELTA_LZSS_WINDOW_SIZE - 1U));
                    uint8_t b = dec->window[idx];
                    if (emit_window_byte(dec, b, emit_cb, cb_ctx) != 0) {
                        return -1;
                    }
                }
                dec->state = DEC_READ_FLAG;
            }
        }
    }

    return 0;
}
