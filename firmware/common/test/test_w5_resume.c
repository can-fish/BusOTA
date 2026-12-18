#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_ota.h"
#include "app_ota_tx.h"
#include "app_update.h"
#include "crc16.h"
#include "ota_proto.h"

static int checks = 0;
static int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        checks++;                                                       \
        if (!(cond)) {                                                  \
            failures++;                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                               \
    } while (0)

static void put_le32(uint8_t *buf, uint32_t value)
{
    buf[0] = (uint8_t)(value & 0xFFU);
    buf[1] = (uint8_t)((value >> 8) & 0xFFU);
    buf[2] = (uint8_t)((value >> 16) & 0xFFU);
    buf[3] = (uint8_t)((value >> 24) & 0xFFU);
}

static void build_image(uint8_t *image, uint32_t len, uint8_t seed)
{
    uint32_t i;

    memset(image, 0, len);
    put_le32(&image[0], 0x20004000UL);
    put_le32(&image[4], 0x08003101UL);
    for (i = 8U; i < len; i++) {
        image[i] = (uint8_t)((i * 17U + seed) & 0xFFU);
    }
}

/* ================= 节点侧：PAUSED 与 START 幂等续传 ================= */

#define NODE_IMAGE_SIZE 103U /* 18 帧，最后 1 字节 */

static uint8_t n_image[NODE_IMAGE_SIZE];
static uint8_t n_flash[OTA_PROTO_MAX_IMAGE_SIZE];
static int n_flash_begin_calls;
static int n_flash_write_calls;
static int n_meta_calls;
static int n_reset_calls;
static int n_send_count;
static uint32_t n_send_id;
static uint8_t n_send_dlc;
static uint8_t n_send_buf[OTA_PROTO_FRAME_DLC];

static int n_flash_begin(void)
{
    n_flash_begin_calls++;
    return 0;
}

static int n_flash_write(uint32_t offset, const uint8_t *data, uint8_t len)
{
    if (offset + len > sizeof(n_flash)) {
        return -1;
    }
    memcpy(&n_flash[offset], data, len);
    n_flash_write_calls++;
    return 0;
}

static int n_flash_check(uint32_t size, uint16_t crc)
{
    return ota_proto_check_image(n_flash, size, crc);
}

static int n_meta_save(uint32_t size, uint16_t crc,
                       uint8_t major, uint8_t minor, uint8_t patch)
{
    (void)size;
    (void)crc;
    (void)major;
    (void)minor;
    (void)patch;
    n_meta_calls++;
    return 0;
}

static int n_send(uint32_t id, const uint8_t *data, uint8_t dlc)
{
    n_send_count++;
    n_send_id = id;
    n_send_dlc = dlc;
    memcpy(n_send_buf, data, dlc);
    return 0;
}

static void n_reset(void)
{
    n_reset_calls++;
}

static const app_update_port_t n_port = {
    n_flash_begin, n_flash_write, n_flash_check, n_meta_save, n_send, n_reset
};

static void n_reset_all(void)
{
    build_image(n_image, sizeof(n_image), 0x23U);
    memset(n_flash, 0xFF, sizeof(n_flash));
    n_flash_begin_calls = 0;
    n_flash_write_calls = 0;
    n_meta_calls = 0;
    n_reset_calls = 0;
    n_send_count = 0;
    n_send_id = 0U;
    n_send_dlc = 0U;
    memset(n_send_buf, 0, sizeof(n_send_buf));
}

static void n_send_ctrl(uint8_t cmd, uint16_t size, uint16_t crc,
                        uint8_t major, uint8_t minor, uint8_t patch,
                        uint32_t now_ms)
{
    ota_proto_ctrl_t ctrl;
    can_frame_t frame;

    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.cmd = cmd;
    ctrl.size = size;
    ctrl.crc16 = crc;
    ctrl.ver_major = major;
    ctrl.ver_minor = minor;
    ctrl.ver_patch = patch;
    memset(&frame, 0, sizeof(frame));
    frame.id = 0x710U;
    frame.dlc = OTA_PROTO_FRAME_DLC;
    CHECK(ota_proto_encode_ctrl(&ctrl, frame.data) == 0);
    app_update_handle_frame(&frame, now_ms);
}

static void n_send_data(uint16_t seq, uint32_t now_ms)
{
    ota_proto_data_t data;
    can_frame_t frame;

    CHECK(ota_proto_make_data_frame(seq, n_image, sizeof(n_image), &data) == 0);
    memset(&frame, 0, sizeof(frame));
    frame.id = 0x711U;
    frame.dlc = OTA_PROTO_FRAME_DLC;
    CHECK(ota_proto_encode_data(&data, frame.data) == 0);
    app_update_handle_frame(&frame, now_ms);
}

static void n_check_ack(uint8_t type, uint8_t err, uint16_t seq)
{
    ota_proto_ack_t ack;

    CHECK(n_send_id == 0x712U);
    CHECK(n_send_dlc == OTA_PROTO_FRAME_DLC);
    CHECK(ota_proto_decode_ack(n_send_buf, n_send_dlc, &ack) == 0);
    CHECK(ack.type == type && ack.err == err && ack.seq == seq);
}

static void test_node_pause_and_resume(void)
{
    uint16_t crc;
    uint16_t total;
    uint16_t seq;

    n_reset_all();
    crc = crc16_ccitt(n_image, (uint16_t)sizeof(n_image));
    total = ota_proto_frame_count(sizeof(n_image));
    app_update_init(&n_port, 1U, 1000U);

    n_send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(n_image), crc, 0U, 5U, 1U,
                1000U);
    n_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    CHECK(n_flash_begin_calls == 1);

    /* 先写前 8 帧，再模拟同参数 START 重试（如 START ACK 丢失） */
    for (seq = 0U; seq < 8U; seq++) {
        n_send_data(seq, 1001U + seq);
        n_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, seq);
    }
    n_send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(n_image), crc, 0U, 5U, 1U,
                1100U);
    n_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 8U);
    CHECK(n_flash_begin_calls == 1);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);

    /* 2s 无数据 -> PAUSED，保留会话和 B 区前缀（重复 START 在 1100ms 刷新超时） */
    app_update_poll(1100U + 1999U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    app_update_poll(1100U + 2000U);
    CHECK(app_update_state() == APP_UPDATE_PAUSED);
    CHECK(memcmp(n_flash, n_image, 8U * 6U) == 0);

    /* PAUSED 下旧 DATA 忽略，不返回 ACK/NACK */
    {
        int before = n_send_count;
        n_send_data(8U, 3110U);
        CHECK(n_send_count == before);
        CHECK(app_update_state() == APP_UPDATE_PAUSED);
    }

    /* 不同参数 START 拒绝，不破坏挂起会话 */
    n_send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(n_image), crc, 0U, 5U, 2U,
                3111U);
    n_check_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BUSY, 0U);
    CHECK(app_update_state() == APP_UPDATE_PAUSED);

    /* 同参数 START 恢复：回 next_seq=8，不重新开始/不擦除前缀 */
    n_send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(n_image), crc, 0U, 5U, 1U,
                3112U);
    n_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 8U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    CHECK(n_flash_begin_calls == 1);
    CHECK(memcmp(n_flash, n_image, 8U * 6U) == 0);

    /* 从断点继续写完 */
    for (seq = 8U; seq < total; seq++) {
        n_send_data(seq, 3113U + seq);
        n_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, seq);
    }
    CHECK(memcmp(n_flash, n_image, sizeof(n_image)) == 0);

    /* 所有帧收完但 END 前再次同参数 START：回 next_seq=total，不重收 */
    n_send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(n_image), crc, 0U, 5U, 1U,
                4000U);
    n_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, total);

    n_send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 4001U);
    n_check_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(n_meta_calls == 1);
    CHECK(app_update_state() == APP_UPDATE_READY);
    app_update_poll(4101U);
    CHECK(n_reset_calls == 1);
}

static void test_node_paused_abort_and_restart(void)
{
    uint16_t crc;

    n_reset_all();
    crc = crc16_ccitt(n_image, (uint16_t)sizeof(n_image));
    app_update_init(&n_port, 1U, 1000U);
    n_send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(n_image), crc, 0U, 5U, 1U,
                1000U);
    n_send_data(0U, 1001U);
    n_send_data(1U, 1002U);
    n_send_data(2U, 1003U);
    app_update_poll(1003U + 2000U);
    CHECK(app_update_state() == APP_UPDATE_PAUSED);

    n_send_ctrl(OTA_PROTO_CMD_ABORT, 0U, 0U, 0U, 0U, 0U, 3100U);
    n_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_IDLE);

    /* ABORT 后允许新会话，fresh START 回 next_seq=0 并重新 flash_begin */
    n_send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(n_image), crc, 0U, 6U, 0U,
                3101U);
    n_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    CHECK(n_flash_begin_calls == 2);

    /* 节点重启（app_update_init）后为 IDLE，同参数 START 也从 0 开始 */
    app_update_init(&n_port, 1U, 4000U);
    CHECK(app_update_state() == APP_UPDATE_IDLE);
    n_send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(n_image), crc, 0U, 6U, 0U,
                4000U);
    n_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    CHECK(n_flash_begin_calls == 3);
}

/* ================= 网关侧：拔 CAN 线挂起与恢复 ================= */

#define GW_IMAGE_SIZE 103U
#define GW_ACK_CAP 4096

enum {
    GW_IDLE = 0,
    GW_RECEIVING = 1,
    GW_PAUSED = 2,
    GW_COMMITTED = 3
};

static uint8_t gw_image[GW_IMAGE_SIZE];
static uint8_t gw_node_image[256];
static uint8_t gw_node_id;
static uint32_t gw_node_size;
static uint16_t gw_node_crc;
static uint8_t gw_ver[3];
static int gw_state;
static uint16_t gw_expected;
static uint16_t gw_last_acked;
static uint16_t gw_total;
static uint32_t gw_last_rx_ms;
static int gw_link_up;
static uint32_t gw_replug_at_ms;
static uint32_t gw_now;
static can_frame_t gw_ack_q[GW_ACK_CAP];
static int gw_ack_head;
static int gw_ack_tail;
static int gw_abort_flag;
static uint32_t gw_abort_at_ms;
static int gw_drop_data_at;
static int gw_data_dropped;
static int gw_drop_end_once;
static int gw_end_dropped;
static int gw_drop_done_once;
static uint32_t gw_unplug_delay_ms;
static int gw_node_reset_on_unplug;
static int gw_node_committed;
static int gw_fresh_starts;
static int gw_resume_starts;
static int gw_abort_ctrl_count;
static int gw_flush_tx_calls;
static int gw_attempts[128];
static char gw_log[8192];

static void gw_log_append(const char *line)
{
    size_t used = strlen(gw_log);

    if (line == NULL || used + 1U >= sizeof(gw_log)) {
        return;
    }
    (void)strncat(gw_log, line, sizeof(gw_log) - used - 1U);
}

static int gw_log_has(const char *text)
{
    return strstr(gw_log, text) != NULL;
}

static void gw_push_ack(uint8_t type, uint8_t err, uint16_t seq)
{
    ota_proto_ack_t ack;
    can_frame_t frame;
    uint32_t ack_id;

    ack.type = type;
    ack.err = err;
    ack.seq = seq;
    memset(&frame, 0, sizeof(frame));
    if (ota_proto_can_id(gw_node_id, OTA_PROTO_CAN_TYPE_ACK, &ack_id) != 0) {
        return;
    }
    frame.id = ack_id;
    frame.dlc = OTA_PROTO_FRAME_DLC;
    if (ota_proto_encode_ack(&ack, frame.data) == 0 && gw_ack_head < GW_ACK_CAP) {
        gw_ack_q[gw_ack_head++] = frame;
    }
}

static void gw_advance(uint32_t ms)
{
    gw_now += ms;

    if (gw_state == GW_RECEIVING &&
        (uint32_t)(gw_now - gw_last_rx_ms) >= 2000U) {
        gw_state = GW_PAUSED;
    }
    if (!gw_link_up && gw_replug_at_ms != 0U &&
        (int32_t)(gw_now - gw_replug_at_ms) >= 0) {
        gw_link_up = 1;
        gw_replug_at_ms = 0U;
        if (gw_node_reset_on_unplug != 0) {
            /* 模拟节点掉电重启：旧 App 回 IDLE，仅保留 B 区半成品，需要从 0 重写 */
            gw_state = GW_IDLE;
            gw_expected = 0U;
            gw_last_acked = 0U;
            gw_node_committed = 0;
        }
    }
    if (gw_abort_at_ms != 0U && (int32_t)(gw_now - gw_abort_at_ms) >= 0) {
        gw_abort_flag = 1;
    }
}

static void gw_disconnect(uint32_t down_ms)
{
    gw_link_up = 0;
    gw_replug_at_ms = gw_now + down_ms;
}

static int gw_send_frame(void *ctx, const can_frame_t *frame)
{
    uint32_t ctrl_id;
    uint32_t data_id;
    (void)ctx;

    if (frame == NULL) {
        return -1;
    }
    gw_advance(0U);
    if (!gw_link_up) {
        return 0; /* 链路断开：帧丢弃，无 ACK */
    }
    if (ota_proto_can_id(gw_node_id, OTA_PROTO_CAN_TYPE_CTRL, &ctrl_id) != 0 ||
        ota_proto_can_id(gw_node_id, OTA_PROTO_CAN_TYPE_DATA, &data_id) != 0) {
        return -1;
    }

    if (frame->id == ctrl_id) {
        ota_proto_ctrl_t ctrl;

        if (ota_proto_decode_ctrl(frame->data, frame->dlc, &ctrl) != 0) {
            return -1;
        }
        if (ctrl.cmd == OTA_PROTO_CMD_START) {
            int same = gw_state == GW_RECEIVING || gw_state == GW_PAUSED;
            if (same != 0 &&
                (ctrl.size != gw_node_size || ctrl.crc16 != gw_node_crc ||
                 ctrl.ver_major != gw_ver[0] || ctrl.ver_minor != gw_ver[1] ||
                 ctrl.ver_patch != gw_ver[2])) {
                gw_push_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BUSY, 0U);
                return 0;
            }
            if (same != 0) {
                gw_state = GW_RECEIVING;
                gw_last_rx_ms = gw_now;
                gw_resume_starts++;
                gw_push_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK,
                            gw_expected);
            } else {
                memset(gw_node_image, 0xFF, sizeof(gw_node_image));
                gw_node_size = ctrl.size;
                gw_node_crc = ctrl.crc16;
                gw_ver[0] = ctrl.ver_major;
                gw_ver[1] = ctrl.ver_minor;
                gw_ver[2] = ctrl.ver_patch;
                gw_total = ota_proto_frame_count(gw_node_size);
                gw_expected = 0U;
                gw_last_acked = 0U;
                gw_state = GW_RECEIVING;
                gw_last_rx_ms = gw_now;
                gw_node_committed = 0;
                gw_fresh_starts++;
                gw_push_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
            }
        } else if (ctrl.cmd == OTA_PROTO_CMD_END) {
            if (gw_drop_end_once != 0 && gw_end_dropped == 0) {
                gw_end_dropped = 1;
                gw_disconnect(gw_unplug_delay_ms);
                return 0;
            }
            if (gw_state != GW_RECEIVING) {
                gw_push_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_IDLE, 0U);
            } else if (gw_expected != gw_total) {
                gw_push_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_SEQ, 0U);
            } else {
                int res = ota_proto_check_image(gw_node_image, gw_node_size,
                                                gw_node_crc);
                if (res == (int)OTA_PROTO_ERR_OK) {
                    gw_state = GW_COMMITTED;
                    gw_node_committed = 1;
                    if (gw_drop_done_once == 0) {
                        gw_push_ack(OTA_PROTO_ACK_DONE,
                                    (uint8_t)OTA_PROTO_ERR_OK, 0U);
                    }
                } else {
                    gw_state = GW_IDLE;
                    gw_push_ack(OTA_PROTO_ACK_DONE, (uint8_t)res, 0U);
                }
            }
        } else {
            gw_abort_ctrl_count++;
            gw_state = GW_IDLE;
            gw_push_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
        }
        return 0;
    }

    if (frame->id == data_id) {
        ota_proto_data_t data;
        uint8_t frame_len;

        if (ota_proto_decode_data(frame->data, frame->dlc, &data) != 0) {
            return -1;
        }
        if (data.seq < 128U) {
            gw_attempts[data.seq]++;
        }
        if (gw_state == GW_PAUSED) {
            return 0; /* 挂起后旧数据帧忽略 */
        }
        if (gw_state != GW_RECEIVING) {
            gw_push_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_IDLE, 0U);
        } else if ((int)data.seq == gw_drop_data_at && gw_data_dropped == 0) {
            gw_data_dropped = 1;
            gw_disconnect(gw_unplug_delay_ms);
        } else if (data.seq < gw_expected) {
            gw_push_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK,
                        gw_last_acked);
        } else if (data.seq == gw_expected) {
            frame_len = ota_proto_frame_size(gw_node_size, data.seq);
            if (frame_len == 0U) {
                gw_push_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_SEQ,
                            gw_expected);
            } else {
                memcpy(&gw_node_image[ota_proto_frame_offset(data.seq)],
                       data.data, frame_len);
                gw_last_rx_ms = gw_now;
                gw_last_acked = data.seq;
                gw_expected++;
                gw_push_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK,
                            data.seq);
            }
        } else {
            gw_push_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_SEQ,
                        gw_expected);
        }
        return 0;
    }
    return 0;
}

static int gw_recv_frame(void *ctx, can_frame_t *frame, uint32_t timeout_ms)
{
    (void)ctx;
    if (frame == NULL) {
        return -1;
    }
    if (gw_ack_tail < gw_ack_head) {
        *frame = gw_ack_q[gw_ack_tail++];
        return 1;
    }
    gw_advance(timeout_ms);
    return 0;
}

static void gw_flush_acks(void *ctx)
{
    (void)ctx;
    gw_ack_head = 0;
    gw_ack_tail = 0;
}

static int gw_abort_requested(void *ctx)
{
    (void)ctx;
    return gw_abort_flag;
}

static void gw_log_line(void *ctx, const char *line)
{
    (void)ctx;
    gw_log_append(line);
}

static uint32_t gw_now_ms(void *ctx)
{
    (void)ctx;
    return gw_now;
}

static int gw_target_confirmed(void *ctx, uint8_t node_id,
                               uint8_t major, uint8_t minor, uint8_t patch)
{
    (void)ctx;
    return gw_node_committed != 0 && node_id == gw_node_id &&
           major == gw_ver[0] && minor == gw_ver[1] && patch == gw_ver[2];
}

static void gw_flush_tx(void *ctx)
{
    (void)ctx;
    gw_flush_tx_calls++;
    gw_ack_head = 0;
    gw_ack_tail = 0;
}

static void gw_reset(void)
{
    build_image(gw_image, sizeof(gw_image), 0x5AU);
    memset(gw_node_image, 0xFF, sizeof(gw_node_image));
    gw_node_id = 1U;
    gw_node_size = 0U;
    gw_node_crc = 0U;
    memset(gw_ver, 0, sizeof(gw_ver));
    gw_state = GW_IDLE;
    gw_expected = 0U;
    gw_last_acked = 0U;
    gw_total = 0U;
    gw_last_rx_ms = 1000U;
    gw_link_up = 1;
    gw_replug_at_ms = 0U;
    gw_now = 1000U;
    gw_ack_head = 0;
    gw_ack_tail = 0;
    gw_abort_flag = 0;
    gw_abort_at_ms = 0U;
    gw_drop_data_at = -1;
    gw_data_dropped = 0;
    gw_drop_end_once = 0;
    gw_end_dropped = 0;
    gw_drop_done_once = 0;
    gw_unplug_delay_ms = 3000U;
    gw_node_reset_on_unplug = 0;
    gw_node_committed = 0;
    gw_fresh_starts = 0;
    gw_resume_starts = 0;
    gw_abort_ctrl_count = 0;
    gw_flush_tx_calls = 0;
    memset(gw_attempts, 0, sizeof(gw_attempts));
    gw_log[0] = '\0';
}

static app_ota_job_t gw_make_job(void)
{
    app_ota_job_t job;

    memset(&job, 0, sizeof(job));
    job.node_mask = APP_OTA_NODE_MASK_A;
    job.size = sizeof(gw_image);
    job.crc16 = crc16_ccitt(gw_image, (uint16_t)sizeof(gw_image));
    job.ver_major = 0U;
    job.ver_minor = 5U;
    job.ver_patch = 1U;
    job.image = gw_image;
    return job;
}

static int gw_run_tx(const app_ota_job_t *job, uint8_t node_id)
{
    const app_ota_tx_io_t io = {
        gw_send_frame,
        gw_recv_frame,
        gw_flush_acks,
        gw_abort_requested,
        gw_log_line,
        gw_now_ms,
        NULL,
        gw_target_confirmed,
        gw_flush_tx,
        NULL
    };

    gw_node_id = node_id;
    return app_ota_tx_run_node(job, node_id, &io);
}

static void test_gw_resume_mid_data(void)
{
    app_ota_job_t job;
    uint16_t total;
    int ret;

    gw_reset();
    job = gw_make_job();
    total = ota_proto_frame_count(sizeof(gw_image));
    gw_drop_data_at = 3;
    gw_unplug_delay_ms = 3000U;

    ret = gw_run_tx(&job, APP_OTA_NODE_A_ID);
    CHECK(ret == APP_OTA_TX_OK);
    CHECK(gw_data_dropped == 1);
    CHECK(gw_fresh_starts == 1);
    CHECK(gw_resume_starts >= 1);
    CHECK(gw_expected == total);
    CHECK(memcmp(gw_node_image, gw_image, sizeof(gw_image)) == 0);
    CHECK(gw_attempts[0] == 1);
    CHECK(gw_attempts[1] == 1);
    CHECK(gw_attempts[2] == 1);
    CHECK(gw_attempts[3] >= 2);
    CHECK(gw_abort_ctrl_count == 0);
    CHECK(gw_flush_tx_calls >= 1);
    CHECK(gw_log_has("[OTA] WAIT_LINK node=A"));
    CHECK(gw_log_has("[OTA] RESUME node=A next_seq=3/18"));
    CHECK(gw_log_has("[OTA] TX ok node=A"));

    /* 节点 B 同一套续传（0x720~0x722） */
    gw_reset();
    job = gw_make_job();
    job.node_mask = APP_OTA_NODE_MASK_B;
    gw_drop_data_at = 5;
    gw_unplug_delay_ms = 3000U;
    ret = gw_run_tx(&job, APP_OTA_NODE_B_ID);
    CHECK(ret == APP_OTA_TX_OK);
    CHECK(gw_fresh_starts == 1);
    CHECK(gw_expected == total);
    CHECK(memcmp(gw_node_image, gw_image, sizeof(gw_image)) == 0);
    CHECK(gw_log_has("[OTA] WAIT_LINK node=B"));
    CHECK(gw_log_has("[OTA] RESUME node=B next_seq=5/18"));
    CHECK(gw_log_has("[OTA] TX ok node=B"));
}

static void test_gw_resume_after_start_loss(void)
{
    app_ota_job_t job;
    int ret;

    gw_reset();
    job = gw_make_job();
    gw_link_up = 0;
    gw_replug_at_ms = gw_now + 2500U;

    ret = gw_run_tx(&job, APP_OTA_NODE_A_ID);
    CHECK(ret == APP_OTA_TX_OK);
    CHECK(gw_fresh_starts == 1);
    CHECK(gw_expected == ota_proto_frame_count(sizeof(gw_image)));
    CHECK(memcmp(gw_node_image, gw_image, sizeof(gw_image)) == 0);
    CHECK(gw_log_has("[OTA] WAIT_LINK node=A"));
    CHECK(gw_log_has("[OTA] RESUME node=A next_seq=0/18"));
    CHECK(gw_log_has("[OTA] TX ok node=A"));
}

static void test_gw_resume_node_reboot_fallback(void)
{
    app_ota_job_t job;
    int ret;

    gw_reset();
    job = gw_make_job();
    gw_drop_data_at = 4;
    gw_unplug_delay_ms = 3000U;
    gw_node_reset_on_unplug = 1;

    ret = gw_run_tx(&job, APP_OTA_NODE_A_ID);
    CHECK(ret == APP_OTA_TX_OK);
    /* 节点重启丢会话：START 回 0，网关从头安全重写并成功 */
    CHECK(gw_fresh_starts == 2);
    CHECK(gw_expected == ota_proto_frame_count(sizeof(gw_image)));
    CHECK(memcmp(gw_node_image, gw_image, sizeof(gw_image)) == 0);
    CHECK(gw_log_has("[OTA] WAIT_LINK node=A"));
    CHECK(gw_log_has("[OTA] RESUME node=A next_seq=0/18"));
    CHECK(gw_log_has("[OTA] TX ok node=A"));
    CHECK(gw_abort_ctrl_count == 0);
}

static void test_gw_end_ack_lost_confirmed(void)
{
    app_ota_job_t job;
    int ret;

    gw_reset();
    job = gw_make_job();
    gw_drop_done_once = 1;

    ret = gw_run_tx(&job, APP_OTA_NODE_A_ID);
    CHECK(ret == APP_OTA_TX_OK);
    CHECK(gw_node_committed == 1);
    CHECK(gw_fresh_starts == 1);
    CHECK(gw_resume_starts == 0);
    CHECK(gw_attempts[0] == 1);
    CHECK(gw_log_has("[OTA] RESUME node=A target=ok"));
    CHECK(gw_log_has("[OTA] TX ok node=A"));
    CHECK(gw_abort_ctrl_count == 0);
}

static void test_gw_end_lost_replayed(void)
{
    app_ota_job_t job;
    int ret;

    gw_reset();
    job = gw_make_job();
    gw_drop_end_once = 1;
    gw_unplug_delay_ms = 3000U;

    ret = gw_run_tx(&job, APP_OTA_NODE_A_ID);
    CHECK(ret == APP_OTA_TX_OK);
    CHECK(gw_end_dropped == 1);
    CHECK(gw_fresh_starts == 1);
    CHECK(gw_expected == ota_proto_frame_count(sizeof(gw_image)));
    CHECK(memcmp(gw_node_image, gw_image, sizeof(gw_image)) == 0);
    CHECK(gw_log_has("[OTA] WAIT_LINK node=A"));
    CHECK(gw_log_has("[OTA] RESUME node=A next_seq=18/18"));
    CHECK(gw_log_has("[OTA] TX ok node=A"));
    CHECK(gw_attempts[0] == 1);
    CHECK(gw_abort_ctrl_count == 0);
}

static void test_gw_abort_while_waiting(void)
{
    app_ota_job_t job;
    int ret;

    gw_reset();
    job = gw_make_job();
    gw_drop_data_at = 2;
    gw_unplug_delay_ms = 100000U;
    gw_abort_at_ms = gw_now + 3000U;

    ret = gw_run_tx(&job, APP_OTA_NODE_A_ID);
    CHECK(ret == APP_OTA_TX_ERR_ABORTED);
    CHECK(gw_log_has("[OTA] WAIT_LINK node=A"));
    CHECK(gw_log_has("[OTA] TX err node=A err=aborted"));
    CHECK(!gw_log_has("[OTA] TX ok"));
}

int main(void)
{
    test_node_pause_and_resume();
    test_node_paused_abort_and_restart();
    test_gw_resume_mid_data();
    test_gw_resume_after_start_loss();
    test_gw_resume_node_reboot_fallback();
    test_gw_end_ack_lost_confirmed();
    test_gw_end_lost_replayed();
    test_gw_abort_while_waiting();

    if (failures == 0) {
        printf("W5 RESUME TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W5 RESUME TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
