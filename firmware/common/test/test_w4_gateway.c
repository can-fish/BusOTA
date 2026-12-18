#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_ota.h"
#include "app_ota_rx.h"
#include "app_ota_tx.h"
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

static char log_buf[8192];

static void log_reset(void)
{
    log_buf[0] = '\0';
}

static void log_append(const char *line)
{
    size_t used = strlen(log_buf);

    if (line == NULL || used + 1U >= sizeof(log_buf)) {
        return;
    }
    (void)strncat(log_buf, line, sizeof(log_buf) - used - 1U);
}

static int log_has(const char *text)
{
    return strstr(log_buf, text) != NULL;
}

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
        image[i] = (uint8_t)((i * 11U + 5U) & 0xFFU);
    }
}

/* ================= 串口行协议 RX 测试 ================= */

static uint8_t rx_image[OTA_PROTO_MAX_IMAGE_SIZE];
static int rx_job_count;
static int rx_submit_fail;
static app_ota_job_t rx_last_job;

static void rx_emit_cb(void *ctx, const char *line)
{
    (void)ctx;
    log_append(line);
}

static int rx_submit_cb(void *ctx, const app_ota_job_t *job)
{
    (void)ctx;
    if (rx_submit_fail != 0) {
        return -1;
    }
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

static void make_data_line(char *out, size_t out_size, uint16_t seq,
                           const uint8_t *data, uint32_t len)
{
    int n;
    uint32_t i;

    n = snprintf(out, out_size, "OTA_DATA seq=%u hex=", (unsigned int)seq);
    for (i = 0U; i < len && n >= 0 && (size_t)n + 2U < out_size; i++) {
        n += snprintf(out + n, out_size - (size_t)n, "%02X", data[i]);
    }
}

static void rx_feed_image_silent(app_ota_rx_t *rx, const uint8_t *image,
                                 uint32_t size, uint32_t chunk, uint32_t now_ms)
{
    char line[512];
    uint32_t offset = 0U;
    uint16_t seq = 0U;

    while (offset < size) {
        uint32_t n = size - offset;
        if (n > chunk) {
            n = chunk;
        }
        make_data_line(line, sizeof(line), seq, &image[offset], n);
        rx_feed_line(rx, line, now_ms + seq);
        offset += n;
        seq++;
    }
}

static void test_rx_protocol(void)
{
    app_ota_rx_t rx;
    const app_ota_rx_io_t io = {rx_emit_cb, rx_submit_cb, NULL};
    uint8_t image[103];
    uint16_t crc;
    char line[512];
    uint32_t i;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    memset(&rx, 0xA5, sizeof(rx));
    rx_job_count = 0;
    rx_submit_fail = 0;
    app_ota_rx_init(&rx, rx_image, sizeof(rx_image), &io);
    CHECK(rx.receiving == 0U && rx.tx_busy == 0U);

    /* BEGIN 正常 */
    log_reset();
    snprintf(line, sizeof(line), "OTA_BEGIN node=A size=103 crc=0x%04X ver=0.3.0",
             (unsigned int)crc);
    rx_feed_line(&rx, line, 1000U);
    CHECK(log_has("[OTA] BEGIN ok node=A size=103"));
    CHECK(rx.receiving == 1U);

    /* 接收中再次 BEGIN -> busy */
    log_reset();
    rx_feed_line(&rx, line, 1001U);
    CHECK(log_has("[OTA] BEGIN err=busy"));
    CHECK(rx.receiving == 1U);

    /* seq 0 正常，重复 seq 0 幂等 ok */
    log_reset();
    make_data_line(line, sizeof(line), 0U, image, 40U);
    rx_feed_line(&rx, line, 1002U);
    CHECK(log_has("[OTA] DATA seq=0 ok"));
    CHECK(rx.received_bytes == 40U);
    CHECK(memcmp(rx_image, image, 40U) == 0);
    log_reset();
    rx_feed_line(&rx, line, 1003U);
    CHECK(log_has("[OTA] DATA seq=0 ok"));
    CHECK(rx.received_bytes == 40U);

    /* 跳号 seq 2 -> err=seq */
    log_reset();
    make_data_line(line, sizeof(line), 2U, &image[40], 10U);
    rx_feed_line(&rx, line, 1004U);
    CHECK(log_has("[OTA] DATA seq=2 err=seq"));
    CHECK(rx.received_bytes == 40U);

    /* 奇数 hex 长度 -> bad_param */
    log_reset();
    rx_feed_line(&rx, "OTA_DATA seq=1 hex=0", 1005U);
    CHECK(log_has("[OTA] DATA seq=1 err=bad_param"));

    /* 补齐 seq 1/2 */
    log_reset();
    make_data_line(line, sizeof(line), 1U, &image[40], 40U);
    rx_feed_line(&rx, line, 1006U);
    CHECK(log_has("[OTA] DATA seq=1 ok"));
    make_data_line(line, sizeof(line), 2U, &image[80], 23U);
    rx_feed_line(&rx, line, 1007U);
    CHECK(log_has("[OTA] DATA seq=2 ok"));
    CHECK(rx.received_bytes == 103U);

    /* 超出预期长度 -> err=size */
    log_reset();
    rx_feed_line(&rx, "OTA_DATA seq=3 hex=00", 1008U);
    CHECK(log_has("[OTA] DATA seq=3 err=size"));

    /* END 成功 -> 提交 job、置 tx_busy */
    log_reset();
    rx_feed_line(&rx, "OTA_END", 1009U);
    CHECK(log_has("[OTA] END ok size=103 crc=0x"));
    CHECK(rx_job_count == 1);
    CHECK(rx.tx_busy == 1U && rx.receiving == 0U);
    CHECK(rx_last_job.node_mask == APP_OTA_NODE_MASK_A);
    CHECK(rx_last_job.size == 103U);
    CHECK(rx_last_job.crc16 == crc);
    CHECK(rx_last_job.ver_major == 0U && rx_last_job.ver_minor == 3U &&
          rx_last_job.ver_patch == 0U);
    CHECK(rx_last_job.image == rx_image);
    CHECK(memcmp(rx_image, image, sizeof(image)) == 0);

    /* tx_busy 时拒绝新 BEGIN */
    log_reset();
    snprintf(line, sizeof(line), "OTA_BEGIN node=A size=103 crc=0x%04X ver=0.3.0",
             (unsigned int)crc);
    rx_feed_line(&rx, line, 1010U);
    CHECK(log_has("[OTA] BEGIN err=busy"));

    /* tx_busy 时 ABORT 置中止请求，tx_finished 清干净 */
    log_reset();
    rx_feed_line(&rx, "OTA_ABORT", 1011U);
    CHECK(log_has("[OTA] ABORT ok"));
    CHECK(app_ota_rx_abort_requested(&rx) == 1);
    app_ota_rx_tx_finished(&rx);
    CHECK(rx.tx_busy == 0U && app_ota_rx_abort_requested(&rx) == 0);

    /* 空闲拒绝非法节点名 */
    log_reset();
    rx_feed_line(&rx, "OTA_BEGIN node=C size=103 crc=0x1234 ver=0.3.0", 1012U);
    CHECK(log_has("[OTA] BEGIN err=bad_param"));
    CHECK(rx.receiving == 0U);

    /* END 长度不足 -> END err=size，不提交 job */
    log_reset();
    rx_feed_line(&rx, "OTA_BEGIN node=A size=10 crc=0x1234 ver=0.3.0", 1013U);
    CHECK(log_has("[OTA] BEGIN ok"));
    make_data_line(line, sizeof(line), 0U, image, 3U);
    rx_feed_line(&rx, line, 1014U);
    log_reset();
    rx_feed_line(&rx, "OTA_END", 1015U);
    CHECK(log_has("[OTA] END err=size"));
    CHECK(rx_job_count == 1 && rx.receiving == 0U);

    /* END CRC 错误 -> END err=crc，不提交 job */
    log_reset();
    snprintf(line, sizeof(line), "OTA_BEGIN node=A size=103 crc=0x%04X ver=0.3.0",
             (unsigned int)(crc ^ 0xFFFFU));
    rx_feed_line(&rx, line, 1016U);
    CHECK(log_has("[OTA] BEGIN ok"));
    rx_feed_image_silent(&rx, image, sizeof(image), 40U, 1017U);
    log_reset();
    rx_feed_line(&rx, "OTA_END", 1020U);
    CHECK(log_has("[OTA] END err=crc"));
    CHECK(rx_job_count == 1 && rx.receiving == 0U);

    /* submit_job 失败 -> END err=busy，清状态可重来 */
    log_reset();
    snprintf(line, sizeof(line), "OTA_BEGIN node=A size=103 crc=0x%04X ver=0.3.0",
             (unsigned int)crc);
    rx_feed_line(&rx, line, 1021U);
    CHECK(log_has("[OTA] BEGIN ok"));
    rx_feed_image_silent(&rx, image, sizeof(image), 40U, 1022U);
    rx_submit_fail = 1;
    log_reset();
    rx_feed_line(&rx, "OTA_END", 1025U);
    CHECK(log_has("[OTA] END err=busy"));
    CHECK(rx_job_count == 1 && rx.tx_busy == 0U && rx.receiving == 0U);
    rx_submit_fail = 0;

    /* 畸形命令与空态命令 */
    log_reset();
    rx_feed_line(&rx, "OTA_BEGIN node=A size=0 crc=0x0000 ver=0.0.0", 1026U);
    CHECK(log_has("[OTA] BEGIN err=bad_param"));
    log_reset();
    rx_feed_line(&rx, "OTA_BEGIN node=A size=103 crc=0xZZZZ ver=0.3.0", 1027U);
    CHECK(log_has("[OTA] BEGIN err=bad_param"));
    log_reset();
    rx_feed_line(&rx, "OTA_DATA seq=0 hex=0", 1028U);
    CHECK(log_has("[OTA] DATA seq=0 err=bad_param"));
    log_reset();
    rx_feed_line(&rx, "OTA_END", 1029U);
    CHECK(log_has("[OTA] END err=idle"));
    log_reset();
    rx_feed_line(&rx, "WHAT", 1030U);
    CHECK(log_has("[OTA] ERR unknown_cmd"));
    log_reset();
    rx_feed_line(&rx, "OTA_STATUS", 1031U);
    CHECK(log_has("[OTA] STATUS rx=0"));

    /* 部分行超时 */
    log_reset();
    for (i = 0U; i < 7U; i++) {
        static const char partial[] = "OTA_BEG";
        app_ota_rx_feed_byte(&rx, (uint8_t)partial[i], 3000U);
    }
    app_ota_rx_poll(&rx, 3999U);
    CHECK(!log_has("[OTA] ERR line_timeout"));
    app_ota_rx_poll(&rx, 4000U);
    CHECK(log_has("[OTA] ERR line_timeout"));
    CHECK(rx.line_len == 0U);

    /* 行过长 */
    log_reset();
    for (i = 0U; i < APP_OTA_RX_LINE_MAX + 10U; i++) {
        app_ota_rx_feed_byte(&rx, (uint8_t)'A', 5000U);
    }
    app_ota_rx_feed_byte(&rx, (uint8_t)'\n', 5000U);
    CHECK(log_has("[OTA] ERR line_too_long"));
    CHECK(rx.line_len == 0U);

    /* DATA 空态 -> err=idle */
    log_reset();
    make_data_line(line, sizeof(line), 0U, image, 1U);
    rx_feed_line(&rx, line, 5001U);
    CHECK(log_has("[OTA] DATA seq=0 err=idle"));
}

/* ================= CAN 调度 TX 测试（mock 节点） ================= */

#define TX_IMAGE_SIZE 103U
#define MOCK_ACK_CAP 1024

static uint8_t tx_image[TX_IMAGE_SIZE];
static uint8_t node_image[256];
static uint32_t node_size;
static uint16_t node_crc;
static uint16_t node_expected_seq;
static uint16_t node_last_acked;
static uint8_t node_receiving;
static int node_attempts[128];
static int mock_drop_data_seq_once;      /* 首次发送该 seq 模拟 CAN 丢帧（无 ACK） */
static int mock_drop_first_window_acks;  /* 首轮窗内帧回 ACK 时丢 ACK 模拟超时 */
static int mock_start_nack_err;          /* 非 0：START 回 NACK(err) */
static int mock_start_silent;            /* 1：START 不回任何 ACK */
static int mock_abort_after_seq;         /* >=0：收到该 seq 后置 abort 请求 */
static uint32_t mock_abort_at_ms;        /* 非 0：mock_now 到达后置 abort 请求 */
static int mock_abort_flag;
static int mock_abort_ctrl_count;
static uint8_t mock_node_id;
static uint32_t mock_now;
static can_frame_t ack_queue[MOCK_ACK_CAP];
static int ack_head;
static int ack_tail;

static void push_ack(uint8_t type, uint8_t err, uint16_t seq)
{
    ota_proto_ack_t ack;
    can_frame_t frame;
    uint32_t ack_id;

    ack.type = type;
    ack.err = err;
    ack.seq = seq;
    memset(&frame, 0, sizeof(frame));
    if (ota_proto_can_id(mock_node_id, OTA_PROTO_CAN_TYPE_ACK, &ack_id) != 0) {
        return;
    }
    frame.id = ack_id;
    frame.dlc = OTA_PROTO_FRAME_DLC;
    if (ota_proto_encode_ack(&ack, frame.data) != 0) {
        return;
    }
    if (ack_head < MOCK_ACK_CAP) {
        ack_queue[ack_head++] = frame;
    }
}

static void mock_node_reset(void)
{
    mock_node_id = APP_OTA_NODE_A_ID;
    memset(node_image, 0xFF, sizeof(node_image));
    node_size = 0U;
    node_crc = 0U;
    node_expected_seq = 0U;
    node_last_acked = 0U;
    node_receiving = 0U;
    memset(node_attempts, 0, sizeof(node_attempts));
    mock_drop_data_seq_once = 0;
    mock_drop_first_window_acks = 0;
    mock_start_nack_err = 0;
    mock_start_silent = 0;
    mock_abort_after_seq = -1;
    mock_abort_at_ms = 0U;
    mock_abort_flag = 0;
    mock_abort_ctrl_count = 0;
    mock_now = 1000U;
    ack_head = 0;
    ack_tail = 0;
    log_reset();
}

static int mock_send_frame(void *ctx, const can_frame_t *frame)
{
    uint32_t ctrl_id;
    uint32_t data_id;
    (void)ctx;

    if (frame == NULL) {
        return -1;
    }
    if (mock_abort_at_ms != 0U &&
        (int32_t)(mock_now - mock_abort_at_ms) >= 0) {
        mock_abort_flag = 1;
    }
    if (ota_proto_can_id(mock_node_id, OTA_PROTO_CAN_TYPE_CTRL, &ctrl_id) != 0 ||
        ota_proto_can_id(mock_node_id, OTA_PROTO_CAN_TYPE_DATA, &data_id) != 0) {
        return -1;
    }
    if (frame->id == ctrl_id) {
        ota_proto_ctrl_t ctrl;
        if (ota_proto_decode_ctrl(frame->data, frame->dlc, &ctrl) != 0) {
            return -1;
        }
        if (ctrl.cmd == OTA_PROTO_CMD_START) {
            if (mock_start_silent != 0) {
                return 0;
            }
            if (mock_start_nack_err != 0) {
                push_ack(OTA_PROTO_ACK_NACK, (uint8_t)mock_start_nack_err, 0U);
                return 0;
            }
            node_size = ctrl.size;
            node_crc = ctrl.crc16;
            node_expected_seq = 0U;
            node_last_acked = 0U;
            node_receiving = 1U;
            memset(node_image, 0xFF, sizeof(node_image));
            push_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
        } else if (ctrl.cmd == OTA_PROTO_CMD_END) {
            int result;
            if (node_receiving == 0U) {
                result = OTA_PROTO_ERR_IDLE;
            } else if (node_expected_seq != ota_proto_frame_count(node_size)) {
                result = OTA_PROTO_ERR_SEQ;
            } else {
                result = ota_proto_check_image(node_image, node_size, node_crc);
            }
            node_receiving = 0U;
            push_ack(OTA_PROTO_ACK_DONE, (uint8_t)result, 0U);
        } else {
            node_receiving = 0U;
            mock_abort_ctrl_count++;
            push_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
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
            node_attempts[data.seq]++;
        }
        if (mock_drop_data_seq_once != 0 &&
            (int)data.seq == mock_drop_data_seq_once &&
            node_attempts[data.seq] == 1) {
            return 0; /* 模拟数据帧在总线丢失：节点完全没收到 */
        }
        if (node_receiving == 0U) {
            push_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_IDLE, 0U);
        } else if (data.seq < node_expected_seq) {
            push_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, node_last_acked);
        } else if (data.seq == node_expected_seq) {
            frame_len = ota_proto_frame_size(node_size, data.seq);
            memcpy(&node_image[ota_proto_frame_offset(data.seq)], data.data, frame_len);
            node_last_acked = data.seq;
            node_expected_seq++;
            if (mock_drop_first_window_acks != 0 && data.seq < 8U &&
                node_attempts[data.seq] == 1) {
                /* 模拟 ACK 丢失：节点已收下但不回 ACK */
            } else {
                push_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, data.seq);
            }
        } else {
            push_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_SEQ, node_expected_seq);
        }
        if (mock_abort_after_seq >= 0 && (int)data.seq >= mock_abort_after_seq) {
            mock_abort_flag = 1;
        }
        return 0;
    }
    return 0;
}

static int mock_recv_frame(void *ctx, can_frame_t *frame, uint32_t timeout_ms)
{
    (void)ctx;
    if (frame == NULL) {
        return -1;
    }
    if (ack_tail < ack_head) {
        *frame = ack_queue[ack_tail++];
        return 1;
    }
    mock_now += timeout_ms;
    if (mock_abort_at_ms != 0U &&
        (int32_t)(mock_now - mock_abort_at_ms) >= 0) {
        mock_abort_flag = 1;
    }
    return 0;
}

static void mock_flush_acks(void *ctx)
{
    (void)ctx;
    ack_head = 0;
    ack_tail = 0;
}

static int mock_abort_requested(void *ctx)
{
    (void)ctx;
    return mock_abort_flag;
}

static void mock_log_line(void *ctx, const char *line)
{
    (void)ctx;
    log_append(line);
}

static uint32_t mock_now_ms(void *ctx)
{
    (void)ctx;
    return mock_now;
}

static int run_tx_job_node(const app_ota_job_t *job, uint8_t node_id)
{
    const app_ota_tx_io_t io = {
        mock_send_frame,
        mock_recv_frame,
        mock_flush_acks,
        mock_abort_requested,
        mock_log_line,
        mock_now_ms,
        NULL,
        NULL,
        NULL,
        NULL
    };
    mock_node_id = node_id;
    return app_ota_tx_run_node(job, node_id, &io);
}

static int run_tx_job(const app_ota_job_t *job)
{
    return run_tx_job_node(job, APP_OTA_NODE_A_ID);
}

static app_ota_job_t make_job(uint16_t crc)
{
    app_ota_job_t job;

    job.node_mask = APP_OTA_NODE_MASK_A;
    job.size = sizeof(tx_image);
    job.crc16 = crc;
    job.ver_major = 0U;
    job.ver_minor = 3U;
    job.ver_patch = 0U;
    job.image = tx_image;
    return job;
}

static void test_tx_protocol(void)
{
    uint16_t crc;
    app_ota_job_t job;
    int ret;

    build_image(tx_image, sizeof(tx_image));
    crc = crc16_ccitt(tx_image, (uint16_t)sizeof(tx_image));
    job = make_job(crc);

    /* 正常传输 */
    mock_node_reset();
    ret = run_tx_job(&job);
    CHECK(ret == APP_OTA_TX_OK);
    CHECK(node_expected_seq == ota_proto_frame_count(sizeof(tx_image)));
    CHECK(memcmp(node_image, tx_image, sizeof(tx_image)) == 0);
    CHECK(log_has("[OTA] TX begin node=A size=103"));
    CHECK(log_has("[OTA] progress node=A"));
    CHECK(log_has("[OTA] TX ok node=A"));
    CHECK(mock_abort_ctrl_count == 0);

    /* 节点 B 使用 0x720/0x721/0x722 同一套下发流程 */
    mock_node_reset();
    {
        app_ota_job_t job_b = job;
        job_b.node_mask = APP_OTA_NODE_MASK_B;
        ret = run_tx_job_node(&job_b, APP_OTA_NODE_B_ID);
        CHECK(ret == APP_OTA_TX_OK);
        CHECK(node_expected_seq == ota_proto_frame_count(sizeof(tx_image)));
        CHECK(memcmp(node_image, tx_image, sizeof(tx_image)) == 0);
        CHECK(log_has("[OTA] TX begin node=B size=103"));
        CHECK(log_has("[OTA] progress node=B"));
        CHECK(log_has("[OTA] TX ok node=B"));
    }

    /* 数据帧丢失（seq=4 首次丢失）-> 节点 NACK(expected=4)，网关重传成功 */
    mock_node_reset();
    mock_drop_data_seq_once = 4;
    ret = run_tx_job(&job);
    CHECK(ret == APP_OTA_TX_OK);
    CHECK(node_attempts[4] >= 2);
    CHECK(memcmp(node_image, tx_image, sizeof(tx_image)) == 0);
    CHECK(log_has("[OTA] NACK node=A err=seq expected=4"));
    CHECK(log_has("[OTA] TX ok node=A"));

    /* 首窗 ACK 全部丢失 -> 50ms 超时后从 base 重发，节点对重复帧幂等 ACK */
    mock_node_reset();
    mock_drop_first_window_acks = 1;
    ret = run_tx_job(&job);
    CHECK(ret == APP_OTA_TX_OK);
    CHECK(log_has("[OTA] ACK timeout node=A retry=1"));
    CHECK(memcmp(node_image, tx_image, sizeof(tx_image)) == 0);
    CHECK(mock_now >= 1050U);

    /* START 被节点 NACK(BUSY) */
    mock_node_reset();
    mock_start_nack_err = OTA_PROTO_ERR_BUSY;
    ret = run_tx_job(&job);
    CHECK(ret == APP_OTA_TX_ERR_START);
    CHECK(log_has("[OTA] TX err node=A err=busy"));
    CHECK(node_attempts[0] == 0);

    /* START 无响应 -> 进入 WAIT_LINK 持续探测，直到上位机 ABORT（不再直接 start_timeout） */
    mock_node_reset();
    mock_start_silent = 1;
    mock_abort_at_ms = 2500U;
    ret = run_tx_job(&job);
    CHECK(ret == APP_OTA_TX_ERR_ABORTED);
    CHECK(log_has("[OTA] WAIT_LINK node=A"));
    CHECK(log_has("[OTA] TX err node=A err=aborted"));
    CHECK(!log_has("start_timeout"));
    CHECK(mock_now >= 2500U);

    /* END 校验 CRC 失败（job CRC 与镜像不符） */
    mock_node_reset();
    {
        app_ota_job_t bad_job = make_job((uint16_t)(crc ^ 0xFFFFU));
        ret = run_tx_job(&bad_job);
        CHECK(ret == APP_OTA_TX_ERR_END);
        CHECK(log_has("[OTA] TX err node=A err=crc"));
    }

    /* 上位机 OTA_ABORT -> 网关发控制 ABORT，日志 DONE err=aborted */
    mock_node_reset();
    mock_abort_after_seq = 3;
    ret = run_tx_job(&job);
    CHECK(ret == APP_OTA_TX_ERR_ABORTED);
    CHECK(log_has("[OTA] TX err node=A err=aborted"));
    CHECK(mock_abort_ctrl_count >= 1);
    CHECK(node_receiving == 0U);
}

int main(void)
{
    test_rx_protocol();
    test_tx_protocol();

    if (failures == 0) {
        printf("W4 GATEWAY TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W4 GATEWAY TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
