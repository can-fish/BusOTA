#include <stdio.h>
#include <string.h>

#include "can_proto.h"
#include "crc16.h"
#include "version.h"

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

int main(void)
{
    test_crc16();
    test_heartbeat_codec();

    if (failures == 0) {
        printf("W2 HOST TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }

    printf("W2 HOST TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
