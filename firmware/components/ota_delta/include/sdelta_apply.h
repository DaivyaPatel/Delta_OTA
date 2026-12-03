#ifndef SDELTA_APPLY_H
#define SDELTA_APPLY_H

#include <stddef.h>
#include <stdint.h>
#include "sdelta_format.h"
#include "sdelta_lzss.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SDELTA_OK       = 0,
    SDELTA_DONE     = 1,
    SDELTA_ERR_ARG  = -1,
    SDELTA_ERR_FMT  = -2,
    SDELTA_ERR_CRC  = -3,
    SDELTA_ERR_IO   = -4,
} sdelta_err_t;

typedef struct {
    int (*src_read)(void *ctx, uint32_t offset, uint8_t *buf, size_t len);
    int (*dst_write_sector)(void *ctx, uint32_t target_offset, const uint8_t *data, size_t len);
    int (*on_sector_committed)(void *ctx,
                               uint32_t committed_target_offset,
                               uint32_t committed_patch_offset,
                               uint32_t running_crc32);
    void *ctx;
} sdelta_io_t;

typedef struct {
    sdelta_io_t        io;
    sdelta_header_t    hdr;
    sdelta_block_hdr_t blk;
    sdelta_lzss_dec_t  lzss;

    uint8_t  sector_buf[SDELTA_SECTOR_SIZE];
    uint8_t  src_read_buf[512];

    uint32_t expected_old_size;
    uint32_t expected_old_crc32;

    uint32_t target_offset;
    uint32_t patch_offset;
    uint32_t running_crc32;

    uint16_t sector_pos;
    uint8_t  stream_state;
    uint8_t  hdr_pos;
    uint8_t  blk_pos;
    uint16_t blk_payload_read;

    /* Opcode decoder state within current block */
    uint8_t  op_state;
    uint8_t  cur_op;
    uint8_t  arg_buf[6];
    uint8_t  arg_pos;
    uint32_t op_src_off;
    uint16_t op_rem_len;
    uint8_t  blk_done;
} sdelta_ctx_t;

_Static_assert(sizeof(sdelta_ctx_t) <= 16384U, "sdelta_ctx_t must fit within 16 KB RAM budget");

/**
 * @brief Initialize a fresh streaming delta reconstruction.
 */
int sdelta_init(sdelta_ctx_t *ctx,
                const sdelta_io_t *io,
                uint32_t old_size,
                uint32_t old_crc32);

/**
 * @brief Resume streaming delta reconstruction from a sector-aligned checkpoint.
 */
int sdelta_init_resume(sdelta_ctx_t *ctx,
                       const sdelta_io_t *io,
                       uint32_t old_size,
                       uint32_t old_crc32,
                       uint32_t new_size,
                       uint32_t new_crc32,
                       uint32_t committed_target_offset,
                       uint32_t committed_patch_offset,
                       uint32_t running_crc32);

/**
 * @brief Feed arbitrary-length slice of the .sdelta patch stream.
 *
 * @return SDELTA_OK while more bytes are expected, SDELTA_DONE when full image
 *         is reconstructed and verified, or negative sdelta_err_t on failure.
 */
int sdelta_feed(sdelta_ctx_t *ctx, const uint8_t *chunk, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* SDELTA_APPLY_H */
