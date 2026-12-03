#ifndef SDELTA_LZSS_H
#define SDELTA_LZSS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDELTA_LZSS_WINDOW_BITS 10U
#define SDELTA_LZSS_WINDOW_SIZE (1U << SDELTA_LZSS_WINDOW_BITS) /* 1024 bytes */
#define SDELTA_LZSS_MIN_MATCH   3U
#define SDELTA_LZSS_MAX_MATCH   18U /* 3 + 15 (4-bit length) */

typedef struct {
    uint8_t  window[SDELTA_LZSS_WINDOW_SIZE];
    uint16_t head;
    uint32_t bit_buf;
    uint8_t  bit_count;
    uint8_t  state;
    uint16_t match_dist;
    uint8_t  match_len;
} sdelta_lzss_dec_t;

_Static_assert(sizeof(sdelta_lzss_dec_t) <= 1056U, "LZSS decoder must fit in ~1 KB RAM");

void sdelta_lzss_dec_init(sdelta_lzss_dec_t *dec);

/**
 * @brief Streaming LZSS decompressor.
 *
 * Consumes compressed bytes from in[0..in_len-1] and emits decompressed bytes
 * via emit_cb(ctx, byte). Returns 0 on success, -1 on error.
 */
typedef int (*sdelta_emit_byte_fn)(void *ctx, uint8_t byte);

int sdelta_lzss_dec_feed(sdelta_lzss_dec_t *dec,
                         const uint8_t *in,
                         size_t in_len,
                         sdelta_emit_byte_fn emit_cb,
                         void *cb_ctx);

#ifdef __cplusplus
}
#endif

#endif /* SDELTA_LZSS_H */
