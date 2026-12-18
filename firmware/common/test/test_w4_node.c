#include <stdint.h>
#include <stdio.h>
#include <string.h>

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

#define TEST_NODE_ID 1U
#define TEST_IMAGE_SIZE 103U /* 奇数长度：18 帧，最后一帧 1 字节 */

static uint8_t mock_b[OTA_PROTO_MAX_IMAGE_SIZE];
static int mock_flash_begin_fail;
static int mock_flash_begin_calls;
static int mock_flash_write_fail;
static int mock_flash_write_calls;
static int mock_flash_check_override; /* -1 表示按真实规则校验 */
static int mock_meta_fail;
static int mock_meta_calls;
static uint32_t mock_meta_size;
static uint16_t mock_meta_crc;
static uint8_t mock_meta_major;
static uint8_t mock_meta_minor;
static uint8_t mock_meta_patch;
static int mock_reset_calls;
static int mock_send_count;
static uint32_t mock_send_id;
static uint8_t mock_send_dlc;
static uint8_t mock_send_data[OTA_PROTO_FRAME_DLC];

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
        image[i] = (uint8_t)((i * 17U + 3U) & 0xFFU);
    }
}

static void mock_reset_all(void)
{
    memset(mock_b, 0xFF, sizeof(mock_b));
    mock_flash_begin_fail = 0;
    mock_flash_begin_calls = 0;
    mock_flash_write_fail = 0;
    mock_flash_write_calls = 0;
    mock_flash_check_override = -1;
    mock_meta_fail = 0;
    mock_meta_calls = 0;
    mock_meta_size = 0U;
    mock_meta_crc = 0U;
    mock_meta_major = 0U;
    mock_meta_minor = 0U;
    mock_meta_patch = 0U;
    mock_reset_calls = 0;
    mock_send_count = 0;
    mock_send_id = 0U;
    mock_send_dlc = 0U;
    memset(mock_send_data, 0, sizeof(mock_send_data));
}

static int mock_flash_begin(void)
{
    mock_flash_begin_calls++;
    return mock_flash_begin_fail ? -1 : 0;
}

static int mock_flash_write(uint32_t offset, const uint8_t *data, uint8_t len)
{
    if (mock_flash_write_fail != 0) {
        return -1;
    }
    if (data == NULL || len == 0U || offset >= sizeof(mock_b) ||
        (uint32_t)len > (sizeof(mock_b) - offset)) {
        return -1;
    }
    memcpy(&mock_b[offset], data, len);
    mock_flash_write_calls++;
    return 0;
}

static int mock_flash_check(uint32_t size, uint16_t crc16)
{
    if (mock_flash_check_override >= 0) {
        return mock_flash_check_override;
    }
    return ota_proto_check_image(mock_b, size, crc16);
}

static int mock_meta_save(uint32_t size, uint16_t crc16,
                          uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch)
{
    mock_meta_calls++;
    mock_meta_size = size;
    mock_meta_crc = crc16;
    mock_meta_major = ver_major;
    mock_meta_minor = ver_minor;
    mock_meta_patch = ver_patch;
    return mock_meta_fail ? 1 : 0;
}

static int mock_send(uint32_t id, const uint8_t *data, uint8_t dlc)
{
    mock_send_count++;
    mock_send_id = id;
    mock_send_dlc = dlc;
    if (data != NULL && dlc <= OTA_PROTO_FRAME_DLC) {
        memcpy(mock_send_data, data, dlc);
    }
    return 0;
}

static void mock_reset(void)
{
    mock_reset_calls++;
}

static const app_update_port_t mock_port = {
    mock_flash_begin,
    mock_flash_write,
    mock_flash_check,
    mock_meta_save,
    mock_send,
    mock_reset
};

static int test_ctrl_id(void)
{
    uint32_t id = 0U;

    if (ota_proto_can_id(TEST_NODE_ID, OTA_PROTO_CAN_TYPE_CTRL, &id) != 0) {
        return 0;
    }
    return (int)id;
}

static int test_data_id(void)
{
    uint32_t id = 0U;

    if (ota_proto_can_id(TEST_NODE_ID, OTA_PROTO_CAN_TYPE_DATA, &id) != 0) {
        return 0;
    }
    return (int)id;
}

static int test_ack_id(void)
{
    uint32_t id = 0U;

    if (ota_proto_can_id(TEST_NODE_ID, OTA_PROTO_CAN_TYPE_ACK, &id) != 0) {
        return 0;
    }
    return (int)id;
}

static void send_ctrl(uint8_t cmd, uint16_t size, uint16_t crc,
                      uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch,
                      uint32_t now_ms)
{
    ota_proto_ctrl_t ctrl;
    can_frame_t frame;

    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.cmd = cmd;
    ctrl.size = size;
    ctrl.crc16 = crc;
    ctrl.ver_major = ver_major;
    ctrl.ver_minor = ver_minor;
    ctrl.ver_patch = ver_patch;
    memset(&frame, 0, sizeof(frame));
    frame.id = (uint32_t)test_ctrl_id();
    frame.dlc = OTA_PROTO_FRAME_DLC;
    CHECK(ota_proto_encode_ctrl(&ctrl, frame.data) == 0);
    app_update_handle_frame(&frame, now_ms);
}

static void send_data(uint16_t seq, const uint8_t *image, uint32_t image_size,
                      uint32_t now_ms)
{
    ota_proto_data_t data;
    can_frame_t frame;

    CHECK(ota_proto_make_data_frame(seq, image, image_size, &data) == 0);
    memset(&frame, 0, sizeof(frame));
    frame.id = (uint32_t)test_data_id();
    frame.dlc = OTA_PROTO_FRAME_DLC;
    CHECK(ota_proto_encode_data(&data, frame.data) == 0);
    app_update_handle_frame(&frame, now_ms);
}

static void check_last_ack(uint8_t type, uint8_t err, uint16_t seq)
{
    ota_proto_ack_t ack;

    CHECK(mock_send_id == (uint32_t)test_ack_id());
    CHECK(mock_send_dlc == OTA_PROTO_FRAME_DLC);
    CHECK(ota_proto_decode_ack(mock_send_data, mock_send_dlc, &ack) == 0);
    CHECK(ack.type == type);
    CHECK(ack.err == err);
    CHECK(ack.seq == seq);
}

static void send_all_frames(const uint8_t *image, uint32_t image_size,
                            uint32_t now_ms)
{
    uint16_t total = ota_proto_frame_count(image_size);
    uint16_t seq;

    for (seq = 0U; seq < total; seq++) {
        send_data(seq, image, image_size, now_ms + seq);
        check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, seq);
    }
}

static void test_node_full_transfer(void)
{
    uint8_t image[TEST_IMAGE_SIZE];
    uint16_t crc;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    mock_reset_all();
    app_update_init(&mock_port, TEST_NODE_ID, 1000U);
    CHECK(app_update_state() == APP_UPDATE_IDLE);
    CHECK(app_update_is_busy() == 0);

    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 1000U);
    CHECK(mock_flash_begin_calls == 1);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    CHECK(app_update_is_busy() == 1);

    /* 重复同参数 START（START ACK 丢失重试）-> 幂等 ACK next_seq=0，不重置 Flash */
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 1001U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(mock_flash_begin_calls == 1);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);

    /* 参数不同的 START -> BUSY，不破坏当前会话 */
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image),
              (uint16_t)(crc ^ 0xFFFFU), 0U, 3U, 0U, 1001U);
    check_last_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BUSY, 0U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);

    /* seq 0 正常接收；重复 seq 0 幂等 ACK 且不重复写 Flash */
    send_data(0U, image, sizeof(image), 1002U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(mock_flash_write_calls == 1);
    CHECK(memcmp(mock_b, image, 6U) == 0);
    send_data(0U, image, sizeof(image), 1003U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(mock_flash_write_calls == 1);

    /* 跳号 seq 2（期望 1）-> NACK SEQ expected=1 且不写 Flash */
    send_data(2U, image, sizeof(image), 1004U);
    check_last_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_SEQ, 1U);
    CHECK(mock_flash_write_calls == 1);

    for (uint16_t seq = 1U; seq < ota_proto_frame_count(sizeof(image)); seq++) {
        send_data(seq, image, sizeof(image), 1005U + seq);
        check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, seq);
    }
    CHECK(mock_flash_write_calls == ota_proto_frame_count(sizeof(image)));
    CHECK(memcmp(mock_b, image, sizeof(image)) == 0);
    CHECK(mock_meta_calls == 0);
    CHECK(mock_reset_calls == 0);

    /* END 校验通过 -> 写元数据 target=B 信息，回复 DONE OK，延时 100ms 复位 */
    send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 2000U);
    check_last_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(mock_meta_calls == 1);
    CHECK(mock_meta_size == sizeof(image));
    CHECK(mock_meta_crc == crc);
    CHECK(mock_meta_major == 0U && mock_meta_minor == 3U && mock_meta_patch == 0U);
    CHECK(app_update_state() == APP_UPDATE_READY);
    CHECK(mock_reset_calls == 0);

    /* READY 期间再次 START -> BUSY */
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 2050U);
    check_last_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BUSY, 0U);

    app_update_poll(2099U);
    CHECK(mock_reset_calls == 0);
    app_update_poll(2100U);
    CHECK(mock_reset_calls == 1);
    app_update_poll(2200U);
    CHECK(mock_reset_calls == 1);
}

static void test_node_bad_start_and_idle(void)
{
    uint8_t image[TEST_IMAGE_SIZE];
    uint16_t crc;
    can_frame_t frame;
    int before;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    mock_reset_all();
    app_update_init(&mock_port, TEST_NODE_ID, 100U);

    /* 空闲状态收到 DATA/END 均返回对应错误 */
    send_data(0U, image, sizeof(image), 100U);
    check_last_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_IDLE, 0U);
    send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 101U);
    check_last_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_IDLE, 0U);

    /* flash_begin 失败 -> NACK FLASH，保持 IDLE */
    mock_flash_begin_fail = 1;
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 102U);
    check_last_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_FLASH, 0U);
    CHECK(app_update_state() == APP_UPDATE_IDLE);
    mock_flash_begin_fail = 0;

    /* START -> ABORT -> IDLE，再发 DATA 为 IDLE */
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 103U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    send_ctrl(OTA_PROTO_CMD_ABORT, 0U, 0U, 0U, 0U, 0U, 104U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_IDLE);
    send_data(0U, image, sizeof(image), 105U);
    check_last_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_IDLE, 0U);

    /* 畸形帧（错误 DLC）返回 BAD_PARAM；其他节点 ID 被忽略 */
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 106U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    memset(&frame, 0, sizeof(frame));
    frame.id = (uint32_t)test_data_id();
    frame.dlc = 7U;
    memset(frame.data, 0, sizeof(frame.data));
    app_update_handle_frame(&frame, 107U);
    check_last_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BAD_PARAM, 0U);

    memset(&frame, 0, sizeof(frame));
    CHECK(ota_proto_can_id(2U, OTA_PROTO_CAN_TYPE_CTRL, &frame.id) == 0);
    frame.dlc = OTA_PROTO_FRAME_DLC;
    {
        ota_proto_ctrl_t ctrl;
        memset(&ctrl, 0, sizeof(ctrl));
        ctrl.cmd = OTA_PROTO_CMD_ABORT;
        CHECK(ota_proto_encode_ctrl(&ctrl, frame.data) == 0);
    }
    before = mock_send_count;
    app_update_handle_frame(&frame, 108U);
    CHECK(mock_send_count == before);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    send_ctrl(OTA_PROTO_CMD_ABORT, 0U, 0U, 0U, 0U, 0U, 109U);
    CHECK(app_update_state() == APP_UPDATE_IDLE);
}

static void test_node_flash_fail_retry(void)
{
    uint8_t image[TEST_IMAGE_SIZE];
    uint16_t crc;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    mock_reset_all();
    app_update_init(&mock_port, TEST_NODE_ID, 500U);

    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 500U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);

    mock_flash_write_fail = 1;
    send_data(0U, image, sizeof(image), 501U);
    check_last_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_FLASH, 0U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    CHECK(mock_flash_write_calls == 0);

    mock_flash_write_fail = 0;
    send_data(0U, image, sizeof(image), 502U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    for (uint16_t seq = 1U; seq < ota_proto_frame_count(sizeof(image)); seq++) {
        send_data(seq, image, sizeof(image), 503U + seq);
        check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, seq);
    }
    send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 700U);
    check_last_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_READY);
}

static void test_node_verify_and_meta_fail(void)
{
    uint8_t image[TEST_IMAGE_SIZE];
    uint16_t crc;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));

    /* 整包 CRC 错误 -> DONE CRC，不写元数据，回 IDLE，不复位 */
    mock_reset_all();
    app_update_init(&mock_port, TEST_NODE_ID, 1000U);
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image),
              (uint16_t)(crc ^ 0xFFFFU), 0U, 3U, 0U, 1000U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    send_all_frames(image, sizeof(image), 1001U);
    send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 1500U);
    check_last_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_CRC, 0U);
    CHECK(mock_meta_calls == 0);
    CHECK(mock_reset_calls == 0);
    CHECK(app_update_state() == APP_UPDATE_IDLE);

    /* 向量表错误 -> DONE VECTOR（CRC 按坏向量镜像计算，确保命中向量检查） */
    build_image(image, sizeof(image));
    put_le32(&image[4], 0x08003100UL); /* bit0=0 非法 Reset 向量 */
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    mock_reset_all();
    app_update_init(&mock_port, TEST_NODE_ID, 2000U);
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 2000U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    send_all_frames(image, sizeof(image), 2001U);
    send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 2500U);
    check_last_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_VECTOR, 0U);
    CHECK(mock_meta_calls == 0);
    CHECK(app_update_state() == APP_UPDATE_IDLE);

    /* 元数据写入失败 -> DONE META，不复位，回 IDLE */
    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    mock_reset_all();
    app_update_init(&mock_port, TEST_NODE_ID, 3000U);
    mock_meta_fail = 1;
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 3000U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    send_all_frames(image, sizeof(image), 3001U);
    send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 3500U);
    check_last_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_META, 0U);
    CHECK(mock_meta_calls == 1);
    CHECK(mock_reset_calls == 0);
    CHECK(app_update_state() == APP_UPDATE_IDLE);

    /* 元数据成功后允许重新开始（模拟失败后旧 A 仍可继续接收新请求） */
    mock_meta_fail = 0;
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 4000U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    send_ctrl(OTA_PROTO_CMD_ABORT, 0U, 0U, 0U, 0U, 0U, 4001U);
    CHECK(app_update_state() == APP_UPDATE_IDLE);

    /* 帧数未收齐就 END -> DONE SEQ，不写元数据 */
    mock_reset_all();
    app_update_init(&mock_port, TEST_NODE_ID, 5000U);
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 5000U);
    send_data(0U, image, sizeof(image), 5001U);
    send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 5002U);
    check_last_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_SEQ, 0U);
    CHECK(mock_meta_calls == 0);
    CHECK(app_update_state() == APP_UPDATE_IDLE);
}

static void test_node_timeout(void)
{
    uint8_t image[TEST_IMAGE_SIZE];
    uint16_t crc;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    mock_reset_all();
    app_update_init(&mock_port, TEST_NODE_ID, 5000U);
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 5000U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);

    app_update_poll(6999U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    app_update_poll(7000U);
    CHECK(app_update_state() == APP_UPDATE_PAUSED);

    /* PAUSED 下旧 DATA 忽略（等待网关 START 探测），不改变会话 */
    {
        int before = mock_send_count;
        send_data(0U, image, sizeof(image), 7001U);
        CHECK(mock_send_count == before);
        CHECK(app_update_state() == APP_UPDATE_PAUSED);
    }

    /* 参数不同的 START 仍拒绝 */
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 4U, 0U, 7002U);
    check_last_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BUSY, 0U);
    CHECK(app_update_state() == APP_UPDATE_PAUSED);

    /* 同参数 START 幂等恢复：回 next_seq=0，不重新 flash_begin，转回 RECEIVING */
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 7003U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    CHECK(mock_flash_begin_calls == 1);

    /* 数据活动会刷新超时时间 */
    mock_reset_all();
    app_update_init(&mock_port, TEST_NODE_ID, 8000U);
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(image), crc, 0U, 3U, 0U, 8000U);
    send_data(0U, image, sizeof(image), 9000U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    app_update_poll(10999U);
    CHECK(app_update_state() == APP_UPDATE_RECEIVING);
    app_update_poll(11000U);
    CHECK(app_update_state() == APP_UPDATE_PAUSED);
}

int main(void)
{
    test_node_full_transfer();
    test_node_bad_start_and_idle();
    test_node_flash_fail_retry();
    test_node_verify_and_meta_fail();
    test_node_timeout();

    if (failures == 0) {
        printf("W4 NODE TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W4 NODE TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
