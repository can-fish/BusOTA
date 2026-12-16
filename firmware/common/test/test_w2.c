#include <stdio.h>
#include <string.h>

#include "can_proto.h"
#include "crc16.h"
#include "version.h"
#include "app_node_proto.h"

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

int main(void)
{
    test_crc16();
    test_heartbeat_codec();
    test_node_proto();

    if (failures == 0) {
        printf("W2 HOST TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }

    printf("W2 HOST TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
