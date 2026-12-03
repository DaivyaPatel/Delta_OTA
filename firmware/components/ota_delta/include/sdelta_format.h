#ifndef SDELTA_FORMAT_H
#define SDELTA_FORMAT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDELTA_MAGIC         0x544C4453U /* "SDLT" little-endian */
#define SDELTA_VERSION       0x0001U
#define SDELTA_SECTOR_SIZE   4096U

#define SDELTA_FLAG_COMPRESSED 0x0001U

typedef enum {
    SDELTA_OP_COPY   = 0x01U, /* src_offset(4B) + len(2B) */
    SDELTA_OP_ADD    = 0x02U, /* src_offset(4B) + len(2B) + diff[len] */
    SDELTA_OP_INSERT = 0x03U, /* len(2B) + literal[len] */
    SDELTA_OP_END    = 0xFFU,
} sdelta_opcode_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t old_size;
    uint32_t old_crc32;
    uint32_t new_size;
    uint32_t new_crc32;
} sdelta_header_t;

_Static_assert(sizeof(sdelta_header_t) == 24U, "sdelta_header_t must be 24 bytes");

typedef struct __attribute__((packed)) {
    uint16_t out_len;     /* Reconstructed output bytes in this block (1..4096) */
    uint16_t payload_len; /* Byte length of opcode stream following this header */
    uint8_t  flags;       /* Bit 0: 1 = LZSS compressed, 0 = raw opcodes */
    uint8_t  reserved;
} sdelta_block_hdr_t;

_Static_assert(sizeof(sdelta_block_hdr_t) == 6U, "sdelta_block_hdr_t must be 6 bytes");

#ifdef __cplusplus
}
#endif

#endif /* SDELTA_FORMAT_H */
