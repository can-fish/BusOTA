#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_ota.h"
#include "app_ota_rx.h"
#include "app_ota_sched.h"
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

static void build_image(uint8_t *image, uint32_t len)
{
    uint32_t i;

    memset(image, 0, len);
    put_le32(&image[0], 0x20004000UL);
    put_le32(&image[4], 0x08003101UL);
    for (i = 8U; i < len; i++) {
        image[i] = (uint8_t)((i * 13U + 7U) & 0xFFU);
    }
}

/* ================= 公共协议节点掩码/ACK ID 辅助 ================= */

static void test_proto_helpers(void)
{
    uint8_t node_id = 0U;

    CHECK(ota_proto_is_ack_id(0x712U, &node_id) == 0 && node_id == 1U);
    CHECK(ota_proto_is_ack_id(0x722U, &node_id) == 0 && node_id == 2U);
    CHECK(ota_proto_is_ack_id(0x7F2U, &node_id) == 0 && node_id == 15U);
    CHECK(ota_proto_is_ack_id(0x711U, &node_id) != 0);
    CHECK(ota_proto_is_ack_id(0x703U, &node_id) != 0);
    CHECK(ota_proto_is_ack_id(0x800U, &node_id) != 0);

    CHECK(ota_proto_node_mask(1U) == OTA_PROTO_NODE_MASK_A);
    CHECK(ota_proto_node_mask(2U) == OTA_PROTO_NODE_MASK_B);
    CHECK(ota_proto_node_mask(3U) == 0U);
    CHECK(strcmp(ota_proto_node_mask_name(OTA_PROTO_NODE_MASK_A), "A") == 0);
    CHECK(strcmp(ota_proto_node_mask_name(OTA_PROTO_NODE_MASK_B), "B") == 0);
    CHECK(strcmp(ota_proto_node_mask_name(OTA_PROTO_NODE_MASK_ALL), "AB") == 0);
    CHECK(strcmp(ota_proto_node_mask_name(0U), "?") == 0);
}

/* ================= 串口 RX：node=B / node=AB ================= */

static char rx_log[4096];
static uint8_t rx_image_buf[OTA_PROTO_MAX_IMAGE_SIZE];
static int rx_job_count;
static app_ota_job_t rx_last_job;

static void rx_log_append(const char *line)
{
    size_t used = strlen(rx_log);

    if (used + 1U < sizeof(rx_log)) {
        (void)strncat(rx_log, line, sizeof(rx_log) - used - 1U);
    }
}

static void rx_emit_cb(void *ctx, const char *line)
{
    (void)ctx;
    rx_log_append(line);
}

static int rx_submit_cb(void *ctx, const app_ota_job_t *job)
{
    (void)ctx;
    rx_last_job = *job;
    rx_job_count++;
    return 0;
}

static void rx_feed_line(app_ota_rx_t *rx, const char *line, uint32_t now_ms)
{
    const char *p;

    for (p = line; *p != '\0'; p++) {
        app_ota_rx_feed_byte(rx, (uint8_t)*p, now_ms);
    }
    app_ota_rx_feed_byte(rx, '\r', now_ms);
    app_ota_rx_feed_byte(rx, '\n', now_ms);
}

static void rx_feed_all(app_ota_rx_t *rx, const uint8_t *image, uint32_t size,
                        uint32_t now_ms)
{
    uint32_t offset = 0U;
    uint32_t seq = 0U;
    char line[512];

    while (offset < size) {
        uint32_t n = size - offset;
        uint32_t i;
        int pos;

        if (n > 128U) {
            n = 128U;
        }
        pos = snprintf(line, sizeof(line), "OTA_DATA seq=%lu hex=",
                       (unsigned long)seq);
        for (i = 0U; i < n && pos >= 0 && (size_t)pos + 2U < sizeof(line); i++) {
            pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "%02X",
                            image[offset + i]);
        }
        rx_feed_line(rx, line, now_ms + seq);
        offset += n;
        seq++;
    }
}

static void test_rx_nodes(void)
{
    app_ota_rx_t rx;
    const app_ota_rx_io_t io = {rx_emit_cb, rx_submit_cb, NULL};
    uint8_t image[103];
    uint16_t crc;
    char line[256];

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    rx_log[0] = '\0';
    rx_job_count = 0;
    app_ota_rx_init(&rx, rx_image_buf, sizeof(rx_image_buf), &io);

    /* 只升节点 B */
    snprintf(line, sizeof(line), "OTA_BEGIN node=B size=103 crc=0x%04X ver=0.5.1",
             (unsigned int)crc);
    rx_feed_line(&rx, line, 100U);
    CHECK(strstr(rx_log, "[OTA] BEGIN ok node=B size=103") != NULL);
    rx_feed_all(&rx, image, sizeof(image), 101U);
    rx_log[0] = '\0';
    rx_feed_line(&rx, "OTA_END", 200U);
    CHECK(strstr(rx_log, "[OTA] END ok size=103") != NULL);
    CHECK(rx_job_count == 1);
    CHECK(rx_last_job.node_mask == OTA_PROTO_NODE_MASK_B);
    CHECK(rx.tx_busy == 1U);
    app_ota_rx_tx_finished(&rx);

    /* 一次上传，目标 A+B */
    rx_log[0] = '\0';
    snprintf(line, sizeof(line), "OTA_BEGIN node=AB size=103 crc=0x%04X ver=0.5.1",
             (unsigned int)crc);
    rx_feed_line(&rx, line, 300U);
    CHECK(strstr(rx_log, "[OTA] BEGIN ok node=AB size=103") != NULL);
    rx_feed_all(&rx, image, sizeof(image), 301U);
    rx_log[0] = '\0';
    rx_feed_line(&rx, "OTA_END", 400U);
    CHECK(rx_job_count == 2);
    CHECK(rx_last_job.node_mask == OTA_PROTO_NODE_MASK_ALL);
    CHECK(rx.tx_busy == 1U);

    /* 批次传输期间拒绝新 BEGIN（镜像缓存仍被占用） */
    rx_log[0] = '\0';
    rx_feed_line(&rx, line, 401U);
    CHECK(strstr(rx_log, "[OTA] BEGIN err=busy") != NULL);
    app_ota_rx_tx_finished(&rx);

    /* 非法节点名 */
    rx_log[0] = '\0';
    rx_feed_line(&rx, "OTA_BEGIN node=ABC size=103 crc=0x1234 ver=0.5.1", 500U);
    CHECK(strstr(rx_log, "[OTA] BEGIN err=bad_param") != NULL);
    CHECK(rx.receiving == 0U);
}

/* ================= 双节点调度顺序/门控 ================= */

static char sched_log[4096];
static int sched_events[16];
static int sched_event_count;
static int sched_preflight_result;
static int sched_tx_result[3];
static int sched_verify_result[3];
static uint8_t sched_preflight_mask;
static uint32_t sched_preflight_timeout;
static uint8_t sched_verify_ver[3];
static uint32_t sched_verify_timeout;

static void record_event(int event)
{
    if (sched_event_count < 16) {
        sched_events[sched_event_count++] = event;
    }
}

static int sched_preflight_cb(void *ctx, uint8_t node_mask, uint32_t timeout_ms)
{
    (void)ctx;
    sched_preflight_mask = node_mask;
    sched_preflight_timeout = timeout_ms;
    record_event(1);
    return sched_preflight_result;
}

static int sched_tx_cb(void *ctx, const app_ota_job_t *job, uint8_t node_id)
{
    (void)ctx;
    CHECK(job != NULL && job->image != NULL);
    record_event(10 + (int)node_id);
    return sched_tx_result[node_id];
}

static int sched_verify_cb(void *ctx, uint8_t node_id,
                           uint8_t ver_major, uint8_t ver_minor,
                           uint8_t ver_patch, uint32_t timeout_ms)
{
    (void)ctx;
    sched_verify_ver[0] = ver_major;
    sched_verify_ver[1] = ver_minor;
    sched_verify_ver[2] = ver_patch;
    sched_verify_timeout = timeout_ms;
    record_event(20 + (int)node_id);
    return sched_verify_result[node_id];
}

static void sched_log_cb(void *ctx, const char *line)
{
    size_t used = strlen(sched_log);
    (void)ctx;

    if (used + 1U < sizeof(sched_log)) {
        (void)strncat(sched_log, line, sizeof(sched_log) - used - 1U);
    }
}

static void sched_reset(void)
{
    sched_log[0] = '\0';
    sched_event_count = 0;
    sched_preflight_result = 0;
    sched_tx_result[1] = APP_OTA_TX_OK;
    sched_tx_result[2] = APP_OTA_TX_OK;
    sched_verify_result[1] = 0;
    sched_verify_result[2] = 0;
    memset(sched_events, 0, sizeof(sched_events));
}

static void test_scheduler(void)
{
    uint8_t image[103];
    uint16_t crc;
    app_ota_job_t job;
    const app_ota_sched_io_t sched_io = {
        sched_preflight_cb,
        sched_tx_cb,
        sched_verify_cb,
        sched_log_cb,
        NULL
    };
    int ret;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    memset(&job, 0, sizeof(job));
    job.node_mask = APP_OTA_NODE_MASK_ALL;
    job.size = sizeof(image);
    job.crc16 = crc;
    job.ver_major = 0U;
    job.ver_minor = 5U;
    job.ver_patch = 1U;
    job.image = image;

    /* AB 成功：预检 -> A 下发 -> A 版本校验 -> B 下发 -> B 版本校验 -> 最终 DONE */
    sched_reset();
    ret = app_ota_sched_run(&job, &sched_io);
    CHECK(ret == APP_OTA_SCHED_OK);
    CHECK(sched_preflight_mask == APP_OTA_NODE_MASK_ALL);
    CHECK(sched_preflight_timeout == APP_OTA_PREFLIGHT_TIMEOUT_MS);
    CHECK(sched_verify_timeout == APP_OTA_VERIFY_TIMEOUT_MS);
    CHECK(sched_verify_ver[0] == 0U && sched_verify_ver[1] == 5U &&
          sched_verify_ver[2] == 1U);
    CHECK(sched_event_count == 5);
    CHECK(sched_events[0] == 1);
    CHECK(sched_events[1] == 11);
    CHECK(sched_events[2] == 21);
    CHECK(sched_events[3] == 12);
    CHECK(sched_events[4] == 22);
    CHECK(strstr(sched_log, "[OTA] NODE A DONE ok ver=v0.5.1") != NULL);
    CHECK(strstr(sched_log, "[OTA] NODE B DONE ok ver=v0.5.1") != NULL);
    CHECK(strstr(sched_log, "[OTA] DONE ok nodes=AB") != NULL);

    /* A 下发失败：不校验 A，也不开始 B */
    sched_reset();
    sched_tx_result[1] = APP_OTA_TX_ERR_DATA;
    ret = app_ota_sched_run(&job, &sched_io);
    CHECK(ret == APP_OTA_SCHED_ERR_TX);
    CHECK(sched_event_count == 2);
    CHECK(sched_events[0] == 1 && sched_events[1] == 11);
    CHECK(strstr(sched_log, "[OTA] DONE err=tx node=A") != NULL);
    CHECK(strstr(sched_log, "[OTA] DONE ok") == NULL);

    /* A 重启版本校验失败：不开始 B */
    sched_reset();
    sched_verify_result[1] = -1;
    ret = app_ota_sched_run(&job, &sched_io);
    CHECK(ret == APP_OTA_SCHED_ERR_VERIFY);
    CHECK(sched_event_count == 3);
    CHECK(sched_events[0] == 1 && sched_events[1] == 11 &&
          sched_events[2] == 21);
    CHECK(strstr(sched_log, "[OTA] DONE err=verify node=A") != NULL);

    /* 预检失败：一个节点都不写 */
    sched_reset();
    sched_preflight_result = -1;
    ret = app_ota_sched_run(&job, &sched_io);
    CHECK(ret == APP_OTA_SCHED_ERR_PREFLIGHT);
    CHECK(sched_event_count == 1);
    CHECK(strstr(sched_log, "[OTA] DONE err=preflight nodes=AB") != NULL);

    /* 仅 B */
    sched_reset();
    job.node_mask = APP_OTA_NODE_MASK_B;
    ret = app_ota_sched_run(&job, &sched_io);
    CHECK(ret == APP_OTA_SCHED_OK);
    CHECK(sched_event_count == 3);
    CHECK(sched_events[0] == 1 && sched_events[1] == 12 &&
          sched_events[2] == 22);
    CHECK(strstr(sched_log, "[OTA] DONE ok nodes=B") != NULL);

    /* 上位机中止 A */
    sched_reset();
    job.node_mask = APP_OTA_NODE_MASK_ALL;
    sched_tx_result[1] = APP_OTA_TX_ERR_ABORTED;
    ret = app_ota_sched_run(&job, &sched_io);
    CHECK(ret == APP_OTA_SCHED_ERR_ABORTED);
    CHECK(sched_event_count == 2);
    CHECK(strstr(sched_log, "[OTA] DONE err=aborted node=A") != NULL);

    /* 非法掩码 */
    sched_reset();
    job.node_mask = 0U;
    ret = app_ota_sched_run(&job, &sched_io);
    CHECK(ret == APP_OTA_SCHED_ERR_PARAM);
    CHECK(sched_event_count == 0);
    job.node_mask = 0x04U;
    ret = app_ota_sched_run(&job, &sched_io);
    CHECK(ret == APP_OTA_SCHED_ERR_PARAM);
    CHECK(sched_event_count == 0);
}

/* ================= 节点 B 复用 app_update（0x720/721/722） ================= */

#define B_IMAGE_SIZE 103U

static uint8_t b_image[B_IMAGE_SIZE];
static uint8_t b_flash[256];
static int b_meta_calls;
static uint32_t b_meta_size;
static uint16_t b_meta_crc;
static uint8_t b_meta_ver[3];
static int b_reset_calls;
static uint32_t b_last_tx_id;
static uint8_t b_last_tx_dlc;
static uint8_t b_last_tx_data[OTA_PROTO_FRAME_DLC];

static int b_flash_begin(void)
{
    memset(b_flash, 0xFF, sizeof(b_flash));
    return 0;
}

static int b_flash_write(uint32_t offset, const uint8_t *data, uint8_t len)
{
    if (offset + len > sizeof(b_flash)) {
        return -1;
    }
    memcpy(&b_flash[offset], data, len);
    return 0;
}

static int b_flash_check(uint32_t size, uint16_t crc16)
{
    return ota_proto_check_image(b_flash, size, crc16);
}

static int b_meta_save(uint32_t size, uint16_t crc16,
                       uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch)
{
    b_meta_calls++;
    b_meta_size = size;
    b_meta_crc = crc16;
    b_meta_ver[0] = ver_major;
    b_meta_ver[1] = ver_minor;
    b_meta_ver[2] = ver_patch;
    return 0;
}

static int b_send(uint32_t id, const uint8_t *data, uint8_t dlc)
{
    b_last_tx_id = id;
    b_last_tx_dlc = dlc;
    memcpy(b_last_tx_data, data, dlc);
    return 0;
}

static void b_reset(void)
{
    b_reset_calls++;
}

static const app_update_port_t b_port = {
    b_flash_begin, b_flash_write, b_flash_check, b_meta_save, b_send, b_reset
};

static void b_send_ctrl(uint8_t cmd, uint16_t size, uint16_t crc,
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
    frame.id = 0x720U;
    frame.dlc = OTA_PROTO_FRAME_DLC;
    CHECK(ota_proto_encode_ctrl(&ctrl, frame.data) == 0);
    app_update_handle_frame(&frame, now_ms);
}

static void b_send_data(uint16_t seq, uint32_t now_ms)
{
    ota_proto_data_t data;
    can_frame_t frame;

    CHECK(ota_proto_make_data_frame(seq, b_image, sizeof(b_image), &data) == 0);
    memset(&frame, 0, sizeof(frame));
    frame.id = 0x721U;
    frame.dlc = OTA_PROTO_FRAME_DLC;
    CHECK(ota_proto_encode_data(&data, frame.data) == 0);
    app_update_handle_frame(&frame, now_ms);
}

static void b_check_ack(uint8_t type, uint8_t err, uint16_t seq)
{
    ota_proto_ack_t ack;

    CHECK(b_last_tx_id == 0x722U);
    CHECK(b_last_tx_dlc == OTA_PROTO_FRAME_DLC);
    CHECK(ota_proto_decode_ack(b_last_tx_data, b_last_tx_dlc, &ack) == 0);
    CHECK(ack.type == type && ack.err == err && ack.seq == seq);
}

static void test_node_b_update(void)
{
    uint16_t crc;
    uint16_t total;
    uint16_t seq;

    build_image(b_image, sizeof(b_image));
    crc = crc16_ccitt(b_image, (uint16_t)sizeof(b_image));
    memset(b_flash, 0xFF, sizeof(b_flash));
    b_meta_calls = 0;
    b_reset_calls = 0;
    b_last_tx_id = 0U;
    b_last_tx_dlc = 0U;
    total = ota_proto_frame_count(sizeof(b_image));

    app_update_init(&b_port, 2U, 1000U);
    CHECK(app_update_state() == APP_UPDATE_IDLE);

    b_send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(b_image), crc, 0U, 5U, 1U,
                1000U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    b_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);

    for (seq = 0U; seq < total; seq++) {
        b_send_data(seq, 1001U + seq);
        b_check_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, seq);
    }
    CHECK(memcmp(b_flash, b_image, sizeof(b_image)) == 0);

    b_send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 2000U);
    CHECK(app_update_state() == APP_UPDATE_READY);
    b_check_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(b_meta_calls == 1);
    CHECK(b_meta_size == sizeof(b_image));
    CHECK(b_meta_crc == crc);
    CHECK(b_meta_ver[0] == 0U && b_meta_ver[1] == 5U && b_meta_ver[2] == 1U);
    CHECK(b_reset_calls == 0);
    app_update_poll(2099U);
    CHECK(b_reset_calls == 0);
    app_update_poll(2100U);
    CHECK(b_reset_calls == 1);
}

int main(void)
{
    test_proto_helpers();
    test_rx_nodes();
    test_scheduler();
    test_node_b_update();

    if (failures == 0) {
        printf("W5 DUAL TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W5 DUAL TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
