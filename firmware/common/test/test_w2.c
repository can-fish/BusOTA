#include <stdio.h>
#include <string.h>

#include "can_proto.h"
#include "crc16.h"
#include "version.h"
#include "app_node_proto.h"
#include "app_gateway.h"
#include "log.h"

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

static void test_crc16(void)
{
    const uint8_t vector[] = "123456789";

    CHECK(crc16_ccitt(vector, 9U) == 0x29B1U);
    CHECK(crc16_ccitt(NULL, 0U) == CRC16_CCITT_INIT);
}

static void test_heartbeat_codec(void)
{
    can_proto_heartbeat_t tx;
    can_proto_heartbeat_t rx;
    uint8_t data[CAN_PROTO_HEARTBEAT_DLC];
    uint16_t crc;

    memset(&tx, 0, sizeof(tx));
    tx.node_id = BUSOTA_NODE_ID_NODE_A;
    tx.fw_major = 0U;
    tx.fw_minor = 2U;
    tx.fw_patch = 0U;
    tx.state = CAN_PROTO_STATE_APP;
    tx.seq = 7U;

    CHECK(can_proto_encode_heartbeat(&tx, data) == 0);
    CHECK(data[0] == BUSOTA_NODE_ID_NODE_A);
    CHECK(data[1] == 0U);
    CHECK(data[2] == 2U);
    CHECK(data[3] == 0U);
    CHECK(data[4] == CAN_PROTO_STATE_APP);
    CHECK(data[5] == 7U);
    crc = crc16_ccitt(data, 6U);
    CHECK(data[6] == (uint8_t)(crc & 0xFFU));
    CHECK(data[7] == (uint8_t)((crc >> 8) & 0xFFU));

    memset(&rx, 0, sizeof(rx));
    CHECK(can_proto_decode_heartbeat(data, 8U, &rx) == 0);
    CHECK(rx.node_id == tx.node_id);
    CHECK(rx.fw_major == tx.fw_major);
    CHECK(rx.fw_minor == tx.fw_minor);
    CHECK(rx.fw_patch == tx.fw_patch);
    CHECK(rx.state == tx.state);
    CHECK(rx.seq == tx.seq);

    /* 任一字节翻转都必须被 CRC 或参数校验拒绝 */
    data[5] ^= 0x01U;
    CHECK(can_proto_decode_heartbeat(data, 8U, &rx) != 0);

    CHECK(can_proto_encode_heartbeat(&tx, data) == 0);
    CHECK(can_proto_decode_heartbeat(data, 7U, &rx) != 0);
    CHECK(can_proto_decode_heartbeat(NULL, 8U, &rx) != 0);
    CHECK(can_proto_decode_heartbeat(data, 8U, NULL) != 0);
    CHECK(can_proto_encode_heartbeat(NULL, data) != 0);

    tx.node_id = 0xFFU;
    CHECK(can_proto_encode_heartbeat(&tx, data) != 0);
}

static int mock_send_result;
static int mock_sent_count;
static uint32_t mock_last_id;
static uint8_t mock_last_dlc;
static uint8_t mock_last_data[8];

static int mock_send(uint32_t id, const uint8_t *data, uint8_t dlc)
{
    if (mock_send_result != 0) {
        return mock_send_result;
    }
    mock_sent_count++;
    mock_last_id = id;
    mock_last_dlc = dlc;
    if (data != NULL && dlc <= 8U) {
        memcpy(mock_last_data, data, dlc);
    }
    return 0;
}

static void test_node_proto(void)
{
    can_proto_heartbeat_t hb;

    mock_send_result = 0;
    mock_sent_count = 0;
    memset(mock_last_data, 0, sizeof(mock_last_data));

    app_node_proto_init(BUSOTA_NODE_ID_NODE_B, 0U, 2U, 0U, mock_send, 1000U);

    app_node_proto_poll(999U);
    CHECK(mock_sent_count == 0);

    app_node_proto_poll(1000U);
    CHECK(mock_sent_count == 1);
    CHECK(mock_last_id == CAN_PROTO_ID_HEARTBEAT);
    CHECK(mock_last_dlc == CAN_PROTO_HEARTBEAT_DLC);
    CHECK(can_proto_decode_heartbeat(mock_last_data, mock_last_dlc, &hb) == 0);
    CHECK(hb.node_id == BUSOTA_NODE_ID_NODE_B);
    CHECK(hb.fw_major == 0U && hb.fw_minor == 2U && hb.fw_patch == 0U);
    CHECK(hb.state == CAN_PROTO_STATE_APP);
    CHECK(hb.seq == 0U);
    CHECK(app_node_proto_tx_count() == 1U);
    CHECK(app_node_proto_fail_count() == 0U);
    CHECK(app_node_proto_last_seq() == 0U);

    app_node_proto_poll(1050U);
    CHECK(mock_sent_count == 1);

    app_node_proto_poll(1100U);
    CHECK(mock_sent_count == 2);
    CHECK(can_proto_decode_heartbeat(mock_last_data, mock_last_dlc, &hb) == 0);
    CHECK(hb.seq == 1U);

    mock_send_result = -1;
    app_node_proto_poll(1200U);
    CHECK(mock_sent_count == 2);
    CHECK(app_node_proto_fail_count() == 1U);
    CHECK(app_node_proto_last_seq() == 1U);

    mock_send_result = 0;
    app_node_proto_poll(1300U);
    CHECK(mock_sent_count == 3);
    CHECK(can_proto_decode_heartbeat(mock_last_data, mock_last_dlc, &hb) == 0);
    CHECK(hb.seq == 2U);

    app_node_proto_set_state(CAN_PROTO_STATE_OTA);
    app_node_proto_poll(1400U);
    CHECK(can_proto_decode_heartbeat(mock_last_data, mock_last_dlc, &hb) == 0);
    CHECK(hb.state == CAN_PROTO_STATE_OTA);
    CHECK(hb.seq == 3U);
}

static char log_capture[16384];
static size_t log_capture_len;

static void capture_sink(const uint8_t *buf, uint16_t len)
{
    size_t space;

    if (len == 0U) {
        return;
    }
    space = sizeof(log_capture) - 1U - log_capture_len;
    if ((size_t)len > space) {
        len = (uint16_t)space;
    }
    memcpy(&log_capture[log_capture_len], buf, len);
    log_capture_len += (size_t)len;
    log_capture[log_capture_len] = '\0';
}

static void capture_reset(void)
{
    log_capture_len = 0U;
    log_capture[0] = '\0';
}

static int capture_has(const char *text)
{
    return strstr(log_capture, text) != NULL;
}

static void make_hb_frame(can_frame_t *frame, uint8_t node_id,
                          uint8_t major, uint8_t minor, uint8_t patch,
                          uint8_t state, uint8_t seq)
{
    can_proto_heartbeat_t hb;

    memset(frame, 0, sizeof(*frame));
    frame->id = CAN_PROTO_ID_HEARTBEAT;
    frame->dlc = CAN_PROTO_HEARTBEAT_DLC;
    hb.node_id = node_id;
    hb.fw_major = major;
    hb.fw_minor = minor;
    hb.fw_patch = patch;
    hb.state = state;
    hb.seq = seq;
    (void)can_proto_encode_heartbeat(&hb, frame->data);
}

static void test_gateway_monitor(void)
{
    can_frame_t frame;
    const app_gateway_node_t *node_a;
    const app_gateway_node_t *node_b;
    app_gateway_bus_stat_t bus;

    log_init(capture_sink);
    capture_reset();

    app_gateway_init(1000U);
    node_a = app_gateway_node(BUSOTA_NODE_ID_NODE_A);
    node_b = app_gateway_node(BUSOTA_NODE_ID_NODE_B);
    CHECK(node_a != NULL);
    CHECK(node_b != NULL);
    CHECK(app_gateway_node(0x33U) == NULL);
    CHECK(app_gateway_report_count() == 0U);
    CHECK(app_gateway_bad_frames() == 0U);

    bus.rx_drop = 2U;
    bus.err_count = 3U;
    bus.lec = 5U;
    bus.tec = 16U;
    bus.rec = 7U;
    app_gateway_set_bus_stat(&bus);

    app_gateway_poll(1999U);
    CHECK(log_capture_len == 0U);

    app_gateway_poll(2000U);
    CHECK(app_gateway_report_count() == 1U);
    CHECK(capture_has("[NET] GW ver=v0.2.0 id=0x00 state=APP online=1 uptime=1000ms hb=1 "));
    CHECK(capture_has("bad=0 drop=2 err=3 lec=5 tec=16 rec=7\r\n"));
    CHECK(capture_has("[NET] NODE-A ver=unknown id=0x01 state=unknown online=0 age=-- hb=0 last_seq=-- bad=0\r\n"));
    CHECK(capture_has("[NET] NODE-B ver=unknown id=0x02 state=unknown online=0 age=-- hb=0 last_seq=-- bad=0\r\n"));

    capture_reset();
    make_hb_frame(&frame, BUSOTA_NODE_ID_NODE_A, 0U, 2U, 0U, CAN_PROTO_STATE_APP, 0U);
    app_gateway_handle_frame(&frame, 2100U);
    CHECK(capture_has("[NET] NODE-A ONLINE id=0x01 ver=v0.2.0 state=APP hb=1\r\n"));
    CHECK(node_a->online == 1U && node_a->rx_count == 1U && node_a->last_seq == 0U);
    CHECK(node_a->fw_major == 0U && node_a->fw_minor == 2U && node_a->fw_patch == 0U);

    capture_reset();
    make_hb_frame(&frame, BUSOTA_NODE_ID_NODE_B, 0U, 2U, 0U, CAN_PROTO_STATE_APP, 5U);
    app_gateway_handle_frame(&frame, 2150U);
    CHECK(capture_has("[NET] NODE-B ONLINE id=0x02 ver=v0.2.0 state=APP hb=1\r\n"));
    CHECK(node_b->online == 1U && node_b->rx_count == 1U && node_b->last_seq == 5U);

    /* CRC 错误帧：不入库、计 bad，并按帧内 node_id 归属 */
    {
        uint8_t saved = frame.data[7];
        frame.data[7] ^= 0x01U;
        app_gateway_handle_frame(&frame, 2200U);
        CHECK(app_gateway_bad_frames() == 1U);
        CHECK(node_b->bad_count == 1U);
        CHECK(node_b->rx_count == 1U);
        frame.data[7] = saved;
    }

    /* DLC 错误帧 */
    frame.dlc = 7U;
    app_gateway_handle_frame(&frame, 2200U);
    CHECK(app_gateway_bad_frames() == 2U);
    CHECK(node_b->bad_count == 2U);

    /* 未知 node_id：CRC 合法但不在监控表内 */
    make_hb_frame(&frame, 0x33U, 9U, 9U, 9U, CAN_PROTO_STATE_APP, 4U);
    app_gateway_handle_frame(&frame, 2200U);
    CHECK(app_gateway_bad_frames() == 3U);

    /* 其他 CAN ID 直接忽略，不计 bad */
    make_hb_frame(&frame, BUSOTA_NODE_ID_NODE_A, 0U, 2U, 0U, CAN_PROTO_STATE_APP, 1U);
    frame.id = CAN_PROTO_ID_STATUS;
    app_gateway_handle_frame(&frame, 2200U);
    CHECK(app_gateway_bad_frames() == 3U);

    /* 节点 A 继续在线；节点 B 超过 500ms 无心跳判离线 */
    capture_reset();
    make_hb_frame(&frame, BUSOTA_NODE_ID_NODE_A, 0U, 2U, 0U, CAN_PROTO_STATE_APP, 1U);
    app_gateway_handle_frame(&frame, 3000U);
    CHECK(capture_has("NODE-A ONLINE") == 0);
    CHECK(node_a->last_seq == 1U && node_a->rx_count == 2U);

    capture_reset();
    app_gateway_poll(3000U);
    CHECK(app_gateway_report_count() == 2U);
    CHECK(node_b->online == 0U);
    CHECK(capture_has("[NET] NODE-B OFFLINE timeout=500ms age=850ms hb=1\r\n"));
    CHECK(capture_has("[NET] GW ver=v0.2.0 id=0x00 state=APP online=1 uptime=2000ms hb=2 "));
    CHECK(capture_has("[NET] NODE-A ver=v0.2.0 id=0x01 state=APP online=1 age=0ms hb=2 last_seq=1 bad=0\r\n"));
    CHECK(capture_has("[NET] NODE-B ver=v0.2.0 id=0x02 state=APP online=0 age=850ms hb=1 last_seq=5 bad=2\r\n"));

    /* 节点 B 恢复上线并打印 ONLINE；版本/状态字段随心跳更新 */
    capture_reset();
    make_hb_frame(&frame, BUSOTA_NODE_ID_NODE_B, 0U, 2U, 0U, CAN_PROTO_STATE_APP, 6U);
    app_gateway_handle_frame(&frame, 3100U);
    CHECK(capture_has("[NET] NODE-B ONLINE id=0x02 ver=v0.2.0 state=APP hb=2\r\n"));
    CHECK(node_b->online == 1U && node_b->rx_count == 2U && node_b->last_seq == 6U);

    make_hb_frame(&frame, BUSOTA_NODE_ID_NODE_A, 1U, 2U, 3U, CAN_PROTO_STATE_OTA, 2U);
    app_gateway_handle_frame(&frame, 3900U);
    make_hb_frame(&frame, BUSOTA_NODE_ID_NODE_B, 1U, 2U, 3U, CAN_PROTO_STATE_OTA, 7U);
    app_gateway_handle_frame(&frame, 3950U);

    capture_reset();
    app_gateway_poll(4000U);
    CHECK(app_gateway_report_count() == 3U);
    CHECK(capture_has("[NET] NODE-A ver=v1.2.3 id=0x01 state=OTA online=1 age=100ms hb=3 last_seq=2 bad=0\r\n"));
    CHECK(capture_has("[NET] NODE-B ver=v1.2.3 id=0x02 state=OTA online=1 age=50ms hb=3 last_seq=7 bad=2\r\n"));

    /* W6 试运行状态 TRIAL 显示 */
    make_hb_frame(&frame, BUSOTA_NODE_ID_NODE_A, 1U, 2U, 4U, CAN_PROTO_STATE_TRIAL, 3U);
    app_gateway_handle_frame(&frame, 4900U);
    make_hb_frame(&frame, BUSOTA_NODE_ID_NODE_B, 1U, 2U, 4U, CAN_PROTO_STATE_TRIAL, 8U);
    app_gateway_handle_frame(&frame, 4950U);

    capture_reset();
    app_gateway_poll(5000U);
    CHECK(app_gateway_report_count() == 4U);
    CHECK(capture_has("[NET] NODE-A ver=v1.2.4 id=0x01 state=TRIAL online=1 age=100ms hb=4 last_seq=3 bad=0\r\n"));
    CHECK(capture_has("[NET] NODE-B ver=v1.2.4 id=0x02 state=TRIAL online=1 age=50ms hb=4 last_seq=8 bad=2\r\n"));
}

int main(void)
{
    test_crc16();
    test_heartbeat_codec();
    test_node_proto();
    test_gateway_monitor();

    if (failures == 0) {
        printf("W2 HOST TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }

    printf("W2 HOST TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
