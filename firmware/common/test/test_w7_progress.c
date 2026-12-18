#include <stdint.h>
#include <stdio.h>
#include <string.h>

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

static void test_progress_codec(void)
{
    ota_proto_progress_t tx;
    ota_proto_progress_t rx;
    uint8_t data[OTA_PROTO_PROGRESS_DLC];
    uint8_t bad[OTA_PROTO_PROGRESS_DLC];

    memset(&tx, 0, sizeof(tx));
    tx.state = (uint8_t)OTA_PROTO_PROGRESS_SENDING;
    tx.active_node = 1U;
    tx.percent = 45U;
    tx.err = (uint8_t)OTA_PROTO_ERR_OK;
    tx.ver_major = 0U;
    tx.ver_minor = 3U;
    tx.ver_patch = 0U;
    tx.node_mask = OTA_PROTO_NODE_MASK_ALL;

    CHECK(OTA_PROTO_CAN_ID_PROGRESS == 0x7F0U);
    CHECK(OTA_PROTO_PROGRESS_DLC == 8U);
    CHECK(ota_proto_encode_progress(&tx, data) == 0);
    CHECK(data[0] == (uint8_t)OTA_PROTO_PROGRESS_SENDING);
    CHECK(data[1] == 1U && data[2] == 45U && data[3] == 0U);
    CHECK(data[4] == 0U && data[5] == 3U && data[6] == 0U);
    CHECK(data[7] == OTA_PROTO_NODE_MASK_ALL);

    memset(&rx, 0, sizeof(rx));
    CHECK(ota_proto_decode_progress(data, OTA_PROTO_PROGRESS_DLC, &rx) == 0);
    CHECK(memcmp(&tx, &rx, sizeof(tx)) == 0);

    /* 0..100 边界与 DONE/ERROR 状态 */
    tx.state = (uint8_t)OTA_PROTO_PROGRESS_DONE;
    tx.active_node = 0U;
    tx.percent = 100U;
    CHECK(ota_proto_encode_progress(&tx, data) == 0);
    CHECK(ota_proto_decode_progress(data, OTA_PROTO_PROGRESS_DLC, &rx) == 0);
    CHECK(rx.state == (uint8_t)OTA_PROTO_PROGRESS_DONE && rx.percent == 100U);

    tx.state = (uint8_t)OTA_PROTO_PROGRESS_ERROR;
    tx.active_node = 2U;
    tx.percent = 0U;
    tx.err = 5U;
    CHECK(ota_proto_encode_progress(&tx, data) == 0);
    CHECK(ota_proto_decode_progress(data, OTA_PROTO_PROGRESS_DLC, &rx) == 0);
    CHECK(rx.err == 5U && rx.state == (uint8_t)OTA_PROTO_PROGRESS_ERROR);

    /* 参数非法编码拒绝 */
    tx.state = (uint8_t)OTA_PROTO_PROGRESS_ERROR + 1U;
    CHECK(ota_proto_encode_progress(&tx, data) != 0);
    tx.state = (uint8_t)OTA_PROTO_PROGRESS_SENDING;
    tx.active_node = 3U;
    CHECK(ota_proto_encode_progress(&tx, data) != 0);
    tx.active_node = 1U;
    tx.percent = 101U;
    CHECK(ota_proto_encode_progress(&tx, data) != 0);
    tx.percent = 50U;
    tx.node_mask = 0x04U;
    CHECK(ota_proto_encode_progress(&tx, data) != 0);
    tx.node_mask = OTA_PROTO_NODE_MASK_A;
    CHECK(ota_proto_encode_progress(&tx, NULL) != 0);
    CHECK(ota_proto_encode_progress(NULL, data) != 0);

    /* 解码边界与非法字段拒绝 */
    CHECK(ota_proto_encode_progress(&tx, data) == 0);
    CHECK(ota_proto_decode_progress(data, 7U, &rx) != 0);
    CHECK(ota_proto_decode_progress(NULL, 8U, &rx) != 0);
    CHECK(ota_proto_decode_progress(data, 8U, NULL) != 0);

    memcpy(bad, data, sizeof(bad));
    bad[0] = (uint8_t)OTA_PROTO_PROGRESS_ERROR + 1U;
    CHECK(ota_proto_decode_progress(bad, 8U, &rx) != 0);
    memcpy(bad, data, sizeof(bad));
    bad[1] = 3U;
    CHECK(ota_proto_decode_progress(bad, 8U, &rx) != 0);
    memcpy(bad, data, sizeof(bad));
    bad[2] = 101U;
    CHECK(ota_proto_decode_progress(bad, 8U, &rx) != 0);
    memcpy(bad, data, sizeof(bad));
    bad[7] = 0x04U;
    CHECK(ota_proto_decode_progress(bad, 8U, &rx) != 0);
}

int main(void)
{
    test_progress_codec();
    if (failures == 0) {
        printf("W7 PROGRESS TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W7 PROGRESS TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
