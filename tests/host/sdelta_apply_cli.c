#include <stdio.h>
#include <stdlib.h>
#include "ota_crc32.h"
#include "sdelta_apply.h"

typedef struct {
    FILE *old_fp;
    FILE *out_fp;
} file_io_ctx_t;

static int file_src_read(void *vctx, uint32_t offset, uint8_t *buf, size_t len)
{
    file_io_ctx_t *io = (file_io_ctx_t *)vctx;
    if (fseek(io->old_fp, (long)offset, SEEK_SET) != 0) {
        return -1;
    }
    return (fread(buf, 1U, len, io->old_fp) == len) ? 0 : -1;
}

static int file_dst_write_sector(void *vctx, uint32_t target_offset, const uint8_t *data, size_t len)
{
    file_io_ctx_t *io = (file_io_ctx_t *)vctx;
    if (fseek(io->out_fp, (long)target_offset, SEEK_SET) != 0) {
        return -1;
    }
    return (fwrite(data, 1U, len, io->out_fp) == len) ? 0 : -1;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "Usage: %s <old.bin> <patch.sdelta> <out.bin>\n", argv[0]);
        return 2;
    }

    FILE *old_fp = fopen(argv[1], "rb");
    FILE *patch_fp = fopen(argv[2], "rb");
    FILE *out_fp = fopen(argv[3], "wb");
    if (!old_fp || !patch_fp || !out_fp) {
        fprintf(stderr, "Failed to open input/output files\n");
        return 1;
    }

    fseek(old_fp, 0, SEEK_END);
    long old_sz = ftell(old_fp);
    fseek(old_fp, 0, SEEK_SET);

    uint32_t old_crc = 0U;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1U, sizeof(buf), old_fp)) > 0U) {
        old_crc = ota_crc32_update(old_crc, buf, n);
    }

    file_io_ctx_t fctx = { .old_fp = old_fp, .out_fp = out_fp };
    sdelta_io_t io = {
        .src_read = file_src_read,
        .dst_write_sector = file_dst_write_sector,
        .on_sector_committed = NULL,
        .ctx = &fctx,
    };

    static sdelta_ctx_t ctx;
    if (sdelta_init(&ctx, &io, (uint32_t)old_sz, old_crc) != SDELTA_OK) {
        return 1;
    }

    int rc = SDELTA_OK;
    uint8_t chunk[1016];
    while ((n = fread(chunk, 1U, sizeof(chunk), patch_fp)) > 0U) {
        rc = sdelta_feed(&ctx, chunk, n);
        if (rc < 0) {
            fprintf(stderr, "sdelta_feed failed with %d\n", rc);
            return 1;
        }
    }

    fclose(old_fp);
    fclose(patch_fp);
    fclose(out_fp);

    if (rc != SDELTA_DONE) {
        fprintf(stderr, "Incomplete patch stream (rc=%d)\n", rc);
        return 1;
    }
    return 0;
}
