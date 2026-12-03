#include <string.h>
#include "ota_crc32.h"
#include "sdelta_apply.h"

enum {
    STREAM_READ_HDR = 0,
    STREAM_READ_BLK_HDR,
    STREAM_READ_BLK_PAYLOAD,
    STREAM_DONE,
};

enum {
    OP_ST_CODE = 0,
    OP_ST_ARGS,
    OP_ST_DATA,
    OP_ST_END,
};

static uint16_t get_u16_le(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8U);
}

static uint32_t get_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) |
           ((uint32_t)p[3] << 24U);
}

static int flush_sector(sdelta_ctx_t *ctx)
{
    if (ctx->sector_pos == 0U) {
        return 0;
    }
    ctx->running_crc32 = ota_crc32_update(ctx->running_crc32, ctx->sector_buf, ctx->sector_pos);
    if (ctx->io.dst_write_sector(ctx->io.ctx, ctx->target_offset, ctx->sector_buf, ctx->sector_pos) != 0) {
        return -1;
    }
    ctx->target_offset += ctx->sector_pos;
    ctx->sector_pos = 0U;

    if (ctx->io.on_sector_committed != NULL) {
        if (ctx->io.on_sector_committed(ctx->io.ctx,
                                        ctx->target_offset,
                                        ctx->patch_offset,
                                        ctx->running_crc32) != 0) {
            return -1;
        }
    }
    return 0;
}

static int emit_target_byte(sdelta_ctx_t *ctx, uint8_t b)
{
    if (ctx->sector_pos >= ctx->blk.out_len || ctx->sector_pos >= SDELTA_SECTOR_SIZE) {
        return -1;
    }
    ctx->sector_buf[ctx->sector_pos++] = b;
    return 0;
}

static int exec_copy_or_add(sdelta_ctx_t *ctx, uint32_t src_off, uint16_t len, int is_add, const uint8_t *diff)
{
    uint32_t done = 0U;
    while (done < len) {
        size_t chunk = len - done;
        if (chunk > sizeof(ctx->src_read_buf)) {
            chunk = sizeof(ctx->src_read_buf);
        }
        if (src_off + done + chunk > ctx->expected_old_size) {
            return -1;
        }
        if (ctx->io.src_read(ctx->io.ctx, src_off + done, ctx->src_read_buf, chunk) != 0) {
            return -1;
        }
        for (size_t i = 0U; i < chunk; i++) {
            uint8_t val = ctx->src_read_buf[i];
            if (is_add) {
                val = (uint8_t)(val + diff[done + i]);
            }
            if (emit_target_byte(ctx, val) != 0) {
                return -1;
            }
        }
        done += (uint32_t)chunk;
    }
    return 0;
}

static int feed_opcode_byte(void *vctx, uint8_t byte)
{
    sdelta_ctx_t *ctx = (sdelta_ctx_t *)vctx;

    if (ctx->op_state == OP_ST_END) {
        return -1;
    }

    if (ctx->op_state == OP_ST_CODE) {
        ctx->cur_op = byte;
        ctx->arg_pos = 0U;
        if (byte == SDELTA_OP_END) {
            ctx->op_state = OP_ST_END;
            ctx->blk_done = 1U;
            return 0;
        }
        if (byte == SDELTA_OP_COPY || byte == SDELTA_OP_ADD || byte == SDELTA_OP_INSERT) {
            ctx->op_state = OP_ST_ARGS;
            return 0;
        }
        return -1;
    }

    if (ctx->op_state == OP_ST_ARGS) {
        uint8_t need = (ctx->cur_op == SDELTA_OP_INSERT) ? 2U : 6U;
        ctx->arg_buf[ctx->arg_pos++] = byte;
        if (ctx->arg_pos < need) {
            return 0;
        }

        if (ctx->cur_op == SDELTA_OP_COPY) {
            uint32_t src_off = get_u32_le(&ctx->arg_buf[0]);
            uint16_t len = get_u16_le(&ctx->arg_buf[4]);
            if (exec_copy_or_add(ctx, src_off, len, 0, NULL) != 0) {
                return -1;
            }
            ctx->op_state = OP_ST_CODE;
        } else if (ctx->cur_op == SDELTA_OP_ADD) {
            ctx->op_src_off = get_u32_le(&ctx->arg_buf[0]);
            ctx->op_rem_len = get_u16_le(&ctx->arg_buf[4]);
            ctx->op_state = (ctx->op_rem_len == 0U) ? OP_ST_CODE : OP_ST_DATA;
        } else { /* SDELTA_OP_INSERT */
            ctx->op_rem_len = get_u16_le(&ctx->arg_buf[0]);
            ctx->op_state = (ctx->op_rem_len == 0U) ? OP_ST_CODE : OP_ST_DATA;
        }
        return 0;
    }

    /* OP_ST_DATA: streaming byte for OP_ADD or OP_INSERT */
    if (ctx->cur_op == SDELTA_OP_INSERT) {
        if (emit_target_byte(ctx, byte) != 0) {
            return -1;
        }
    } else { /* SDELTA_OP_ADD */
        if (exec_copy_or_add(ctx, ctx->op_src_off, 1U, 1, &byte) != 0) {
            return -1;
        }
        ctx->op_src_off++;
    }

    ctx->op_rem_len--;
    if (ctx->op_rem_len == 0U) {
        ctx->op_state = OP_ST_CODE;
    }
    return 0;
}

static void reset_block_state(sdelta_ctx_t *ctx)
{
    ctx->blk_pos = 0U;
    ctx->blk_payload_read = 0U;
    ctx->sector_pos = 0U;
    ctx->op_state = OP_ST_CODE;
    ctx->blk_done = 0U;
    sdelta_lzss_dec_init(&ctx->lzss);
}

int sdelta_init(sdelta_ctx_t *ctx,
                const sdelta_io_t *io,
                uint32_t old_size,
                uint32_t old_crc32)
{
    if (ctx == NULL || io == NULL || io->src_read == NULL || io->dst_write_sector == NULL) {
        return SDELTA_ERR_ARG;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->io = *io;
    ctx->expected_old_size = old_size;
    ctx->expected_old_crc32 = old_crc32;
    ctx->stream_state = STREAM_READ_HDR;
    reset_block_state(ctx);
    return SDELTA_OK;
}

int sdelta_init_resume(sdelta_ctx_t *ctx,
                       const sdelta_io_t *io,
                       uint32_t old_size,
                       uint32_t old_crc32,
                       uint32_t new_size,
                       uint32_t new_crc32,
                       uint32_t committed_target_offset,
                       uint32_t committed_patch_offset,
                       uint32_t running_crc32)
{
    int rc = sdelta_init(ctx, io, old_size, old_crc32);
    if (rc != SDELTA_OK) {
        return rc;
    }
    if (committed_patch_offset < sizeof(sdelta_header_t) ||
        (committed_target_offset % SDELTA_SECTOR_SIZE) != 0U) {
        return SDELTA_ERR_ARG;
    }
    ctx->hdr.magic = SDELTA_MAGIC;
    ctx->hdr.version = SDELTA_VERSION;
    ctx->hdr.old_size = old_size;
    ctx->hdr.old_crc32 = old_crc32;
    ctx->hdr.new_size = new_size;
    ctx->hdr.new_crc32 = new_crc32;
    ctx->target_offset = committed_target_offset;
    ctx->patch_offset = committed_patch_offset;
    ctx->running_crc32 = running_crc32;
    ctx->stream_state = (committed_target_offset == new_size) ? STREAM_DONE : STREAM_READ_BLK_HDR;
    return SDELTA_OK;
}

int sdelta_feed(sdelta_ctx_t *ctx, const uint8_t *chunk, size_t len)
{
    if (ctx == NULL || (chunk == NULL && len > 0U)) {
        return SDELTA_ERR_ARG;
    }
    if (ctx->stream_state == STREAM_DONE) {
        return SDELTA_DONE;
    }

    size_t i = 0U;
    while (i < len) {
        if (ctx->stream_state == STREAM_READ_HDR) {
            uint8_t *hdr_bytes = (uint8_t *)&ctx->hdr;
            hdr_bytes[ctx->hdr_pos++] = chunk[i++];
            ctx->patch_offset++;
            if (ctx->hdr_pos == sizeof(sdelta_header_t)) {
                if (ctx->hdr.magic != SDELTA_MAGIC || ctx->hdr.version != SDELTA_VERSION) {
                    return SDELTA_ERR_FMT;
                }
                if (ctx->hdr.old_size != ctx->expected_old_size ||
                    ctx->hdr.old_crc32 != ctx->expected_old_crc32) {
                    return SDELTA_ERR_CRC;
                }
                if (ctx->hdr.new_size == 0U) {
                    ctx->stream_state = STREAM_DONE;
                    return (ctx->hdr.new_crc32 == 0U) ? SDELTA_DONE : SDELTA_ERR_CRC;
                }
                ctx->stream_state = STREAM_READ_BLK_HDR;
                reset_block_state(ctx);
            }
        } else if (ctx->stream_state == STREAM_READ_BLK_HDR) {
            uint8_t *blk_bytes = (uint8_t *)&ctx->blk;
            blk_bytes[ctx->blk_pos++] = chunk[i++];
            ctx->patch_offset++;
            if (ctx->blk_pos == sizeof(sdelta_block_hdr_t)) {
                if (ctx->blk.out_len == 0U || ctx->blk.out_len > SDELTA_SECTOR_SIZE ||
                    ctx->blk.payload_len == 0U) {
                    return SDELTA_ERR_FMT;
                }
                ctx->stream_state = STREAM_READ_BLK_PAYLOAD;
            }
        } else if (ctx->stream_state == STREAM_READ_BLK_PAYLOAD) {
            size_t rem_blk = (size_t)(ctx->blk.payload_len - ctx->blk_payload_read);
            size_t avail = len - i;
            size_t take = (avail < rem_blk) ? avail : rem_blk;

            if (ctx->blk.flags & 0x01U) {
                if (sdelta_lzss_dec_feed(&ctx->lzss, &chunk[i], take, feed_opcode_byte, ctx) != 0) {
                    return SDELTA_ERR_FMT;
                }
            } else {
                for (size_t k = 0U; k < take; k++) {
                    if (feed_opcode_byte(ctx, chunk[i + k]) != 0) {
                        return SDELTA_ERR_FMT;
                    }
                }
            }

            i += take;
            ctx->blk_payload_read = (uint16_t)(ctx->blk_payload_read + take);
            ctx->patch_offset += (uint32_t)take;

            if (ctx->blk_payload_read == ctx->blk.payload_len) {
                if (!ctx->blk_done || ctx->sector_pos != ctx->blk.out_len) {
                    return SDELTA_ERR_FMT;
                }
                if (flush_sector(ctx) != 0) {
                    return SDELTA_ERR_IO;
                }
                if (ctx->target_offset == ctx->hdr.new_size) {
                    if (ctx->running_crc32 != ctx->hdr.new_crc32) {
                        return SDELTA_ERR_CRC;
                    }
                    ctx->stream_state = STREAM_DONE;
                    return SDELTA_DONE;
                }
                if (ctx->target_offset > ctx->hdr.new_size) {
                    return SDELTA_ERR_FMT;
                }
                ctx->stream_state = STREAM_READ_BLK_HDR;
                reset_block_state(ctx);
            }
        } else {
            return SDELTA_ERR_FMT;
        }
    }

    return SDELTA_OK;
}
