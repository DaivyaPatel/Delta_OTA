#include <string.h>
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ota_crc32.h"
#include "ota_crash.h"
#include "ota_engine.h"
#include "sdelta_apply.h"

typedef struct {
    const esp_partition_t *src_part;
    const esp_partition_t *dst_part;
    ota_journal_t         *journal;
    uint32_t               expected_patch_offset;
    uint32_t               patch_size;
    uint32_t               patch_crc32;
    uint32_t               target_size;
    uint32_t               target_crc32;
    bool                   session_active;
} engine_session_t;

static engine_session_t s_sess;
static sdelta_ctx_t s_delta_ctx;
static uint8_t s_verify_buf[4096];

static void put_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8U) & 0xFFU);
    p[2] = (uint8_t)((v >> 16U) & 0xFFU);
    p[3] = (uint8_t)((v >> 24U) & 0xFFU);
}

static uint32_t get_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) |
           ((uint32_t)p[3] << 24U);
}

static uint32_t compute_partition_crc32(const esp_partition_t *part, uint32_t size)
{
    uint32_t crc = 0U;
    uint32_t off = 0U;
    while (off < size) {
        size_t chunk = size - off;
        if (chunk > sizeof(s_verify_buf)) {
            chunk = sizeof(s_verify_buf);
        }
        if (esp_partition_read(part, off, s_verify_buf, chunk) != ESP_OK) {
            return 0U;
        }
        crc = ota_crc32_update(crc, s_verify_buf, chunk);
        off += (uint32_t)chunk;
    }
    return crc;
}

static int delta_src_read(void *vctx, uint32_t offset, uint8_t *buf, size_t len)
{
    engine_session_t *s = (engine_session_t *)vctx;
    return (esp_partition_read(s->src_part, offset, buf, len) == ESP_OK) ? 0 : -1;
}

static int delta_dst_write_sector(void *vctx, uint32_t target_offset, const uint8_t *data, size_t len)
{
    engine_session_t *s = (engine_session_t *)vctx;
    if (esp_partition_erase_range(s->dst_part, target_offset, SDELTA_SECTOR_SIZE) != ESP_OK) {
        return -1;
    }
    return (esp_partition_write(s->dst_part, target_offset, data, len) == ESP_OK) ? 0 : -1;
}

static int delta_on_sector_committed(void *vctx,
                                     uint32_t committed_target_offset,
                                     uint32_t committed_patch_offset,
                                     uint32_t running_crc32)
{
    engine_session_t *s = (engine_session_t *)vctx;
    ota_journal_record_t next = s->journal->current;
    next.state = OTA_STATE_DOWNLOADING;
    next.committed_target_offset = committed_target_offset;
    next.committed_patch_offset = committed_patch_offset;
    next.running_crc32 = running_crc32;
    return ota_journal_commit(s->journal, &next);
}

static void send_nack(const ota_engine_cfg_t *cfg, uint16_t seq, uint32_t expected_off, uint8_t err_code)
{
    static ota_frame_t nack;
    nack.version = OTA_PROTO_VERSION;
    nack.msg_type = OTA_MSG_CHUNK_NACK;
    nack.seq_num = seq;
    nack.payload_len = 5U;
    put_u32_le(&nack.payload[0], expected_off);
    nack.payload[4] = err_code;
    ota_proto_send_frame(cfg->transport, &nack, 1000U);
}

static void handle_hello(const ota_engine_cfg_t *cfg, const ota_frame_t *rx)
{
    static ota_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.version = OTA_PROTO_VERSION;
    tx.msg_type = OTA_MSG_HELLO_ACK;
    tx.seq_num = rx->seq_num;
    tx.payload_len = 36U;

    const ota_journal_record_t *cur = &cfg->journal->current;
    bool crash_pending = cfg->crash_report_pending || ota_crash_is_pending(cfg->journal);
    tx.payload[0] = cur->active_slot;
    tx.payload[1] = cur->state;
    tx.payload[2] = crash_pending ? OTA_FLAG_COREDUMP_PENDING : 0U;
    tx.payload[3] = cur->boot_attempts;
    put_u32_le(&tx.payload[4], cur->committed_target_offset);
    put_u32_le(&tx.payload[8], cur->committed_patch_offset);
    put_u32_le(&tx.payload[12], cur->running_crc32);
    put_u32_le(&tx.payload[16], cur->rollback_count);
    if (cfg->fw_version != NULL) {
        strncpy((char *)&tx.payload[20], cfg->fw_version, 15U);
    }

    ota_proto_send_frame(cfg->transport, &tx, 1000U);
}

static void handle_ota_start(const ota_engine_cfg_t *cfg, const ota_frame_t *rx)
{
    if (rx->payload_len != 16U) {
        send_nack(cfg, rx->seq_num, 0U, 1U);
        return;
    }

    uint32_t target_size = get_u32_le(&rx->payload[0]);
    uint32_t target_crc = get_u32_le(&rx->payload[4]);
    uint32_t patch_size = get_u32_le(&rx->payload[8]);
    uint32_t patch_crc = get_u32_le(&rx->payload[12]);

    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *target = esp_ota_get_next_update_partition(running);
    if (running == NULL || target == NULL || target_size == 0U || target_size > target->size) {
        send_nack(cfg, rx->seq_num, 0U, 2U);
        return;
    }

    s_sess.src_part = running;
    s_sess.dst_part = target;
    s_sess.journal = cfg->journal;
    s_sess.target_size = target_size;
    s_sess.target_crc32 = target_crc;
    s_sess.patch_size = patch_size;
    s_sess.patch_crc32 = patch_crc;

    uint32_t old_size = running->size;
    esp_image_metadata_t run_meta;
    esp_partition_pos_t run_pos = { .offset = running->address, .size = running->size };
    if (esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &run_pos, &run_meta) == ESP_OK) {
        old_size = run_meta.image_len;
    }
    uint32_t old_crc = compute_partition_crc32(running, old_size);

    sdelta_io_t delta_io = {
        .src_read = delta_src_read,
        .dst_write_sector = delta_dst_write_sector,
        .on_sector_committed = delta_on_sector_committed,
        .ctx = &s_sess,
    };

    const ota_journal_record_t *cur = &cfg->journal->current;
    bool can_resume = (cur->state == OTA_STATE_DOWNLOADING &&
                       cur->target_image_size == target_size &&
                       cur->target_image_crc32 == target_crc &&
                       cur->patch_crc32 == patch_crc &&
                       cur->committed_target_offset > 0U &&
                       (cur->committed_target_offset % SDELTA_SECTOR_SIZE) == 0U &&
                       cur->committed_patch_offset >= sizeof(sdelta_header_t));

    if (can_resume) {
        uint32_t verified_crc = compute_partition_crc32(target, cur->committed_target_offset);
        if (verified_crc != cur->running_crc32) {
            can_resume = false;
        }
    }

    if (can_resume) {
        if (sdelta_init_resume(&s_delta_ctx, &delta_io, old_size, old_crc,
                               target_size, target_crc,
                               cur->committed_target_offset,
                               cur->committed_patch_offset,
                               cur->running_crc32) != SDELTA_OK) {
            can_resume = false;
        } else {
            s_sess.expected_patch_offset = cur->committed_patch_offset;
        }
    }

    if (!can_resume) {
        if (sdelta_init(&s_delta_ctx, &delta_io, old_size, old_crc) != SDELTA_OK) {
            send_nack(cfg, rx->seq_num, 0U, 3U);
            return;
        }
        ota_journal_record_t next = *cur;
        next.state = OTA_STATE_DOWNLOADING;
        next.active_slot = (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) ? OTA_SLOT_A : OTA_SLOT_B;
        next.target_slot = (target->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) ? OTA_SLOT_A : OTA_SLOT_B;
        next.boot_attempts = 0U;
        next.target_image_size = target_size;
        next.target_image_crc32 = target_crc;
        next.committed_target_offset = 0U;
        next.committed_patch_offset = 0U;
        next.running_crc32 = 0U;
        next.patch_crc32 = patch_crc;
        ota_journal_commit(cfg->journal, &next);
        s_sess.expected_patch_offset = 0U;
    }

    s_sess.session_active = true;

    static ota_frame_t tx;
    tx.version = OTA_PROTO_VERSION;
    tx.msg_type = OTA_MSG_OTA_RESUME_INFO;
    tx.seq_num = rx->seq_num;
    tx.payload_len = 12U;
    put_u32_le(&tx.payload[0], cfg->journal->current.committed_target_offset);
    put_u32_le(&tx.payload[4], cfg->journal->current.committed_patch_offset);
    put_u32_le(&tx.payload[8], cfg->journal->current.running_crc32);
    ota_proto_send_frame(cfg->transport, &tx, 1000U);
}

static void handle_patch_chunk(const ota_engine_cfg_t *cfg, const ota_frame_t *rx)
{
    if (!s_sess.session_active || rx->payload_len <= 4U) {
        send_nack(cfg, rx->seq_num, s_sess.expected_patch_offset, 1U);
        return;
    }

    uint32_t offset = get_u32_le(&rx->payload[0]);
    if (offset != s_sess.expected_patch_offset) {
        send_nack(cfg, rx->seq_num, s_sess.expected_patch_offset, 2U);
        return;
    }

    size_t data_len = (size_t)(rx->payload_len - 4U);
    int rc = sdelta_feed(&s_delta_ctx, &rx->payload[4], data_len);
    if (rc < 0) {
        send_nack(cfg, rx->seq_num, s_sess.expected_patch_offset, (uint8_t)(-rc));
        return;
    }

    s_sess.expected_patch_offset += (uint32_t)data_len;

    static ota_frame_t ack;
    ack.version = OTA_PROTO_VERSION;
    ack.msg_type = OTA_MSG_CHUNK_ACK;
    ack.seq_num = rx->seq_num;
    ack.payload_len = 8U;
    put_u32_le(&ack.payload[0], s_sess.expected_patch_offset);
    put_u32_le(&ack.payload[4], s_delta_ctx.target_offset);
    ota_proto_send_frame(cfg->transport, &ack, 1000U);
}

static void handle_ota_finish(const ota_engine_cfg_t *cfg, const ota_frame_t *rx)
{
    if (!s_sess.session_active || s_delta_ctx.target_offset != s_sess.target_size) {
        send_nack(cfg, rx->seq_num, s_sess.expected_patch_offset, 10U);
        return;
    }

    uint32_t final_crc = compute_partition_crc32(s_sess.dst_part, s_sess.target_size);
    if (final_crc != s_sess.target_crc32) {
        send_nack(cfg, rx->seq_num, s_sess.expected_patch_offset, 11U);
        return;
    }

    esp_image_metadata_t img_meta;
    esp_partition_pos_t img_pos = {
        .offset = s_sess.dst_part->address,
        .size = s_sess.dst_part->size,
    };
    if (esp_image_verify(ESP_IMAGE_VERIFY, &img_pos, &img_meta) != ESP_OK) {
        send_nack(cfg, rx->seq_num, s_sess.expected_patch_offset, 12U);
        return;
    }

    if (esp_ota_set_boot_partition(s_sess.dst_part) != ESP_OK) {
        send_nack(cfg, rx->seq_num, s_sess.expected_patch_offset, 13U);
        return;
    }

    ota_journal_record_t next = cfg->journal->current;
    next.state = OTA_STATE_PENDING_VERIFY;
    next.boot_attempts = 0U;
    ota_journal_commit(cfg->journal, &next);

    static ota_frame_t ack;
    ack.version = OTA_PROTO_VERSION;
    ack.msg_type = OTA_MSG_CHUNK_ACK;
    ack.seq_num = rx->seq_num;
    ack.payload_len = 8U;
    put_u32_le(&ack.payload[0], s_sess.expected_patch_offset);
    put_u32_le(&ack.payload[4], s_sess.target_size);
    ota_proto_send_frame(cfg->transport, &ack, 1000U);

    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

esp_err_t ota_engine_poll(const ota_engine_cfg_t *cfg, uint32_t timeout_ms)
{
    if (cfg == NULL || cfg->transport == NULL || cfg->journal == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    static ota_frame_t rx;
    int rc = ota_proto_recv_frame(cfg->transport, &rx, timeout_ms);
    if (rc == OTA_PROTO_ERR_TIMEOUT) {
        return ESP_OK;
    }
    if (rc == OTA_PROTO_ERR_CRC || rc == OTA_PROTO_ERR_FRAME) {
        send_nack(cfg, 0U, s_sess.expected_patch_offset, 0xFEU);
        return ESP_OK;
    }
    if (rc < 0) {
        return ESP_FAIL;
    }

    switch (rx.msg_type) {
    case OTA_MSG_PING: {
        static ota_frame_t pong;
        pong = rx;
        pong.msg_type = OTA_MSG_PONG;
        ota_proto_send_frame(cfg->transport, &pong, 1000U);
        break;
    }
    case OTA_MSG_HELLO:
        handle_hello(cfg, &rx);
        break;
    case OTA_MSG_OTA_START:
        handle_ota_start(cfg, &rx);
        break;
    case OTA_MSG_PATCH_CHUNK:
        handle_patch_chunk(cfg, &rx);
        break;
    case OTA_MSG_OTA_FINISH:
        handle_ota_finish(cfg, &rx);
        break;
    case OTA_MSG_CRASH_REPORT: {
        static ota_frame_t tx;
        static ota_crash_report_t report;
        memset(&tx, 0, sizeof(tx));
        tx.version = OTA_PROTO_VERSION;
        tx.msg_type = OTA_MSG_CRASH_REPORT;
        tx.seq_num = rx.seq_num;
        if (ota_crash_extract(cfg->journal, &report) == ESP_OK) {
            tx.payload_len = sizeof(ota_crash_report_t);
            memcpy(tx.payload, &report, sizeof(ota_crash_report_t));
        }
        ota_proto_send_frame(cfg->transport, &tx, 1000U);
        break;
    }
    case OTA_MSG_CRASH_ACK: {
        ota_crash_clear(cfg->journal);
        static ota_frame_t ack;
        memset(&ack, 0, sizeof(ack));
        ack.version = OTA_PROTO_VERSION;
        ack.msg_type = OTA_MSG_CHUNK_ACK;
        ack.seq_num = rx.seq_num;
        ack.payload_len = 8U;
        ota_proto_send_frame(cfg->transport, &ack, 1000U);
        break;
    }
    default:
        send_nack(cfg, rx.seq_num, s_sess.expected_patch_offset, 0xFFU);
        break;
    }

    return ESP_OK;
}
