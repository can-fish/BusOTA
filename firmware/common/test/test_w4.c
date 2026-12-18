#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "crc16.h"
#include "flash_layout.h"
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
    put_le32(&image[0], 0x20004000UL); /* 初始 MSP 在 SRAM 内且 4 字节对齐 */
    put_le32(&image[4], 0x08003101UL); /* Reset 向量在 A 区且 bit0=1 */
    for (i = 8U; i < len; i++) {
        image[i] = (uint8_t)((i * 13U + 7U) & 0xFFU);
    }
}

static void test_can_id(void)
{
    uint32_t id = 0U;

    CHECK(ota_proto_can_id(1U, OTA_PROTO_CAN_TYPE_CTRL, &id) == 0 && id == 0x710U);
    CHECK(ota_proto_can_id(1U, OTA_PROTO_CAN_TYPE_DATA, &id) == 0 && id == 0x711U);
    CHECK(ota_proto_can_id(1U, OTA_PROTO_CAN_TYPE_ACK, &id) == 0 && id == 0x712U);
    CHECK(ota_proto_can_id(2U, OTA_PROTO_CAN_TYPE_CTRL, &id) == 0 && id == 0x720U);
    CHECK(ota_proto_can_id(2U, OTA_PROTO_CAN_TYPE_DATA, &id) == 0 && id == 0x721U);
    CHECK(ota_proto_can_id(2U, OTA_PROTO_CAN_TYPE_ACK, &id) == 0 && id == 0x722U);
    CHECK(ota_proto_can_id(15U, OTA_PROTO_CAN_TYPE_ACK, &id) == 0 && id == 0x7F2U);

    CHECK(ota_proto_can_id(0U, OTA_PROTO_CAN_TYPE_CTRL, &id) != 0);
    CHECK(ota_proto_can_id(16U, OTA_PROTO_CAN_TYPE_CTRL, &id) != 0);
    CHECK(ota_proto_can_id(1U, (ota_proto_can_type_t)3, &id) != 0);
    CHECK(ota_proto_can_id(1U, OTA_PROTO_CAN_TYPE_CTRL, NULL) != 0);
}

static int tail_is_zero(const uint8_t *data, uint32_t start)
{
    uint32_t i;

    for (i = start; i < OTA_PROTO_FRAME_DLC; i++) {
        if (data[i] != 0U) {
            return 0;
        }
    }
    return 1;
}

static void test_ctrl_codec(void)
{
    ota_proto_ctrl_t tx;
    ota_proto_ctrl_t rx;
    uint8_t data[OTA_PROTO_FRAME_DLC];
    uint8_t bad[OTA_PROTO_FRAME_DLC];

    memset(&tx, 0, sizeof(tx));
    tx.cmd = OTA_PROTO_CMD_START;
    tx.size = 15992U; /* 0x3E78 */
    tx.crc16 = 0x1A2BU;
    tx.ver_major = 0U;
    tx.ver_minor = 3U;
    tx.ver_patch = 0U;

    CHECK(ota_proto_encode_ctrl(&tx, data) == 0);
    CHECK(data[0] == OTA_PROTO_CMD_START);
    CHECK(data[1] == 0x78U && data[2] == 0x3EU);
    CHECK(data[3] == 0x2BU && data[4] == 0x1AU);
    CHECK(data[5] == 0U && data[6] == 3U && data[7] == 0U);

    memset(&rx, 0xAA, sizeof(rx));
    CHECK(ota_proto_decode_ctrl(data, OTA_PROTO_FRAME_DLC, &rx) == 0);
    CHECK(rx.cmd == tx.cmd);
    CHECK(rx.size == tx.size);
    CHECK(rx.crc16 == tx.crc16);
    CHECK(rx.ver_major == tx.ver_major);
    CHECK(rx.ver_minor == tx.ver_minor);
    CHECK(rx.ver_patch == tx.ver_patch);

    /* size 边界：1 和 24KB 合法，0 与 24KB+1 非法 */
    tx.size = 1U;
    CHECK(ota_proto_encode_ctrl(&tx, data) == 0);
    CHECK(ota_proto_decode_ctrl(data, OTA_PROTO_FRAME_DLC, &rx) == 0 && rx.size == 1U);
    tx.size = OTA_PROTO_MAX_IMAGE_SIZE;
    CHECK(ota_proto_encode_ctrl(&tx, data) == 0);
    CHECK(ota_proto_decode_ctrl(data, OTA_PROTO_FRAME_DLC, &rx) == 0 &&
          rx.size == OTA_PROTO_MAX_IMAGE_SIZE);
    tx.size = 0U;
    CHECK(ota_proto_encode_ctrl(&tx, data) != 0);
    tx.size = OTA_PROTO_MAX_IMAGE_SIZE + 1U;
    CHECK(ota_proto_encode_ctrl(&tx, data) != 0);

    tx.size = 1024U;
    CHECK(ota_proto_encode_ctrl(&tx, data) == 0);
    memcpy(bad, data, sizeof(bad));
    bad[1] = 0x00U;
    bad[2] = 0x00U;
    CHECK(ota_proto_decode_ctrl(bad, OTA_PROTO_FRAME_DLC, &rx) != 0);
    memcpy(bad, data, sizeof(bad));
    bad[2] = 0x60U; /* 0x6001 = 24577 */
    bad[1] = 0x01U;
    CHECK(ota_proto_decode_ctrl(bad, OTA_PROTO_FRAME_DLC, &rx) != 0);

    /* END/ABORT：编码时忽略并清零其余字段，解码时非 0 字段必须拒绝 */
    tx.cmd = OTA_PROTO_CMD_END;
    tx.size = 123U;
    tx.crc16 = 0xFFFFU;
    tx.ver_major = 9U;
    tx.ver_minor = 9U;
    tx.ver_patch = 9U;
    CHECK(ota_proto_encode_ctrl(&tx, data) == 0);
    CHECK(data[0] == OTA_PROTO_CMD_END && tail_is_zero(data, 1U));
    CHECK(ota_proto_decode_ctrl(data, OTA_PROTO_FRAME_DLC, &rx) == 0);
    CHECK(rx.cmd == OTA_PROTO_CMD_END && rx.size == 0U && rx.crc16 == 0U);
    memcpy(bad, data, sizeof(bad));
    bad[1] = 1U;
    CHECK(ota_proto_decode_ctrl(bad, OTA_PROTO_FRAME_DLC, &rx) != 0);

    tx.cmd = OTA_PROTO_CMD_ABORT;
    CHECK(ota_proto_encode_ctrl(&tx, data) == 0);
    CHECK(data[0] == OTA_PROTO_CMD_ABORT && tail_is_zero(data, 1U));
    CHECK(ota_proto_decode_ctrl(data, OTA_PROTO_FRAME_DLC, &rx) == 0);
    CHECK(rx.cmd == OTA_PROTO_CMD_ABORT);

    /* 非法命令与空参数/DLC */
    tx.cmd = 0U;
    CHECK(ota_proto_encode_ctrl(&tx, data) != 0);
    tx.cmd = 4U;
    CHECK(ota_proto_encode_ctrl(&tx, data) != 0);
    memcpy(bad, data, sizeof(bad));
    bad[0] = 0U;
    CHECK(ota_proto_decode_ctrl(bad, OTA_PROTO_FRAME_DLC, &rx) != 0);
    bad[0] = 4U;
    CHECK(ota_proto_decode_ctrl(bad, OTA_PROTO_FRAME_DLC, &rx) != 0);
    CHECK(ota_proto_decode_ctrl(data, 7U, &rx) != 0);
    CHECK(ota_proto_decode_ctrl(NULL, OTA_PROTO_FRAME_DLC, &rx) != 0);
    CHECK(ota_proto_decode_ctrl(data, OTA_PROTO_FRAME_DLC, NULL) != 0);
    CHECK(ota_proto_encode_ctrl(NULL, data) != 0);
    CHECK(ota_proto_encode_ctrl(&tx, NULL) != 0);
}

static void test_data_codec(void)
{
    ota_proto_data_t tx;
    ota_proto_data_t rx;
    uint8_t data[OTA_PROTO_FRAME_DLC];
    uint8_t bad[OTA_PROTO_FRAME_DLC];
    uint32_t i;

    memset(&tx, 0, sizeof(tx));
    tx.seq = 0x0123U;
    for (i = 0U; i < OTA_PROTO_DATA_BYTES; i++) {
        tx.data[i] = (uint8_t)(0x10U + i);
    }
    CHECK(ota_proto_encode_data(&tx, data) == 0);
    CHECK(data[0] == 0x23U && data[1] == 0x01U);
    for (i = 0U; i < OTA_PROTO_DATA_BYTES; i++) {
        CHECK(data[2U + i] == (uint8_t)(0x10U + i));
    }
    memset(&rx, 0, sizeof(rx));
    CHECK(ota_proto_decode_data(data, OTA_PROTO_FRAME_DLC, &rx) == 0);
    CHECK(rx.seq == tx.seq && memcmp(rx.data, tx.data, OTA_PROTO_DATA_BYTES) == 0);

    tx.seq = OTA_PROTO_MAX_SEQ;
    CHECK(ota_proto_encode_data(&tx, data) == 0);
    CHECK(ota_proto_decode_data(data, OTA_PROTO_FRAME_DLC, &rx) == 0 &&
          rx.seq == OTA_PROTO_MAX_SEQ);
    tx.seq = OTA_PROTO_MAX_SEQ + 1U;
    CHECK(ota_proto_encode_data(&tx, data) != 0);
    memcpy(bad, data, sizeof(bad));
    bad[0] = 0x00U;
    bad[1] = 0x10U; /* 4096 = 0x1000 */
    CHECK(ota_proto_decode_data(bad, OTA_PROTO_FRAME_DLC, &rx) != 0);

    CHECK(ota_proto_decode_data(data, 7U, &rx) != 0);
    CHECK(ota_proto_decode_data(NULL, OTA_PROTO_FRAME_DLC, &rx) != 0);
    CHECK(ota_proto_decode_data(data, OTA_PROTO_FRAME_DLC, NULL) != 0);
    CHECK(ota_proto_encode_data(NULL, data) != 0);
    CHECK(ota_proto_encode_data(&tx, NULL) != 0);
}

static void test_ack_codec(void)
{
    ota_proto_ack_t tx;
    ota_proto_ack_t rx;
    uint8_t data[OTA_PROTO_FRAME_DLC];
    uint8_t bad[OTA_PROTO_FRAME_DLC];

    memset(&tx, 0, sizeof(tx));
    tx.type = OTA_PROTO_ACK_ACK;
    tx.err = (uint8_t)OTA_PROTO_ERR_OK;
    tx.seq = 42U;
    CHECK(ota_proto_encode_ack(&tx, data) == 0);
    CHECK(data[0] == OTA_PROTO_ACK_ACK && data[1] == 0U);
    CHECK(data[2] == 42U && data[3] == 0U && tail_is_zero(data, 4U));
    CHECK(ota_proto_decode_ack(data, OTA_PROTO_FRAME_DLC, &rx) == 0);
    CHECK(rx.type == tx.type && rx.err == tx.err && rx.seq == tx.seq);

    tx.type = OTA_PROTO_ACK_NACK;
    tx.err = (uint8_t)OTA_PROTO_ERR_SEQ;
    tx.seq = 5U;
    CHECK(ota_proto_encode_ack(&tx, data) == 0);
    CHECK(ota_proto_decode_ack(data, OTA_PROTO_FRAME_DLC, &rx) == 0);
    CHECK(rx.type == OTA_PROTO_ACK_NACK);
    CHECK(rx.err == (uint8_t)OTA_PROTO_ERR_SEQ && rx.seq == 5U);

    tx.type = OTA_PROTO_ACK_DONE;
    tx.err = (uint8_t)OTA_PROTO_ERR_OK;
    tx.seq = 0U;
    CHECK(ota_proto_encode_ack(&tx, data) == 0);
    CHECK(ota_proto_decode_ack(data, OTA_PROTO_FRAME_DLC, &rx) == 0);
    CHECK(rx.type == OTA_PROTO_ACK_DONE && rx.err == 0U && rx.seq == 0U);
    tx.err = (uint8_t)OTA_PROTO_ERR_CRC;
    CHECK(ota_proto_encode_ack(&tx, data) == 0);
    CHECK(ota_proto_decode_ack(data, OTA_PROTO_FRAME_DLC, &rx) == 0);
    CHECK(rx.err == (uint8_t)OTA_PROTO_ERR_CRC);

    /* 边界与语义非法：W5 续传 START ACK 的 next_seq 可等于总帧数 4096 */
    tx.type = OTA_PROTO_ACK_ACK;
    tx.err = (uint8_t)OTA_PROTO_ERR_OK;
    tx.seq = OTA_PROTO_MAX_SEQ;
    CHECK(ota_proto_encode_ack(&tx, data) == 0);
    tx.seq = OTA_PROTO_MAX_FRAMES;
    CHECK(ota_proto_encode_ack(&tx, data) == 0);
    CHECK(ota_proto_decode_ack(data, OTA_PROTO_FRAME_DLC, &rx) == 0);
    CHECK(rx.seq == OTA_PROTO_MAX_FRAMES);
    tx.seq = OTA_PROTO_MAX_FRAMES + 1U;
    CHECK(ota_proto_encode_ack(&tx, data) != 0);
    tx.type = OTA_PROTO_ACK_ACK;
    tx.err = 1U;
    CHECK(ota_proto_encode_ack(&tx, data) != 0);
    tx.type = OTA_PROTO_ACK_NACK;
    tx.err = 0U;
    CHECK(ota_proto_encode_ack(&tx, data) != 0);
    tx.type = OTA_PROTO_ACK_NACK;
    tx.err = 0x0AU;
    CHECK(ota_proto_encode_ack(&tx, data) != 0);
    tx.type = OTA_PROTO_ACK_NACK;
    tx.err = (uint8_t)OTA_PROTO_ERR_SEQ;
    tx.seq = 3U;
    CHECK(ota_proto_encode_ack(&tx, data) == 0);
    memcpy(bad, data, sizeof(bad));
    bad[4] = 1U;
    CHECK(ota_proto_decode_ack(bad, OTA_PROTO_FRAME_DLC, &rx) != 0);
    tx.type = OTA_PROTO_ACK_DONE;
    tx.err = 0U;
    tx.seq = 1U;
    CHECK(ota_proto_encode_ack(&tx, data) != 0);
    tx.type = 4U;
    tx.seq = 0U;
    CHECK(ota_proto_encode_ack(&tx, data) != 0);

    CHECK(ota_proto_decode_ack(NULL, OTA_PROTO_FRAME_DLC, &rx) != 0);
    CHECK(ota_proto_decode_ack(data, 7U, &rx) != 0);
    CHECK(ota_proto_decode_ack(data, OTA_PROTO_FRAME_DLC, NULL) != 0);
    CHECK(ota_proto_encode_ack(NULL, data) != 0);
    CHECK(ota_proto_encode_ack(&tx, NULL) != 0);
}

static void test_frame_helpers(void)
{
    uint8_t image[13];
    ota_proto_data_t frame;
    uint32_t i;

    build_image(image, sizeof(image));
    CHECK(OTA_PROTO_MAX_FRAMES == 4096U);
    CHECK(ota_proto_frame_count(0U) == 0U);
    CHECK(ota_proto_frame_count(OTA_PROTO_MAX_IMAGE_SIZE + 1U) == 0U);
    CHECK(ota_proto_frame_count(1U) == 1U);
    CHECK(ota_proto_frame_count(6U) == 1U);
    CHECK(ota_proto_frame_count(7U) == 2U);
    CHECK(ota_proto_frame_count(128U) == 22U);
    CHECK(ota_proto_frame_count(OTA_PROTO_MAX_IMAGE_SIZE) == 4096U);
    CHECK(ota_proto_frame_offset(0U) == 0U);
    CHECK(ota_proto_frame_offset(1U) == 6U);
    CHECK(ota_proto_frame_offset(OTA_PROTO_MAX_SEQ) == 24570U);
    CHECK(ota_proto_frame_size(7U, 0U) == 6U);
    CHECK(ota_proto_frame_size(7U, 1U) == 1U);
    CHECK(ota_proto_frame_size(7U, 2U) == 0U);
    CHECK(ota_proto_frame_size(6U, 0U) == 6U);
    CHECK(ota_proto_frame_size(6U, 1U) == 0U);

    CHECK(ota_proto_make_data_frame(0U, image, sizeof(image), &frame) == 0);
    CHECK(frame.seq == 0U);
    for (i = 0U; i < OTA_PROTO_DATA_BYTES; i++) {
        CHECK(frame.data[i] == image[i]);
    }
    CHECK(ota_proto_make_data_frame(1U, image, sizeof(image), &frame) == 0);
    CHECK(frame.seq == 1U && memcmp(frame.data, &image[6], 6U) == 0);
    CHECK(ota_proto_make_data_frame(2U, image, sizeof(image), &frame) == 0);
    CHECK(frame.seq == 2U && frame.data[0] == image[12]);
    for (i = 1U; i < OTA_PROTO_DATA_BYTES; i++) {
        CHECK(frame.data[i] == 0U);
    }
    CHECK(ota_proto_make_data_frame(3U, image, sizeof(image), &frame) != 0);
    CHECK(ota_proto_make_data_frame(0U, image, 0U, &frame) != 0);
    CHECK(ota_proto_make_data_frame(0U, image, OTA_PROTO_MAX_IMAGE_SIZE + 1U, &frame) != 0);
    CHECK(ota_proto_make_data_frame(0U, NULL, sizeof(image), &frame) != 0);
    CHECK(ota_proto_make_data_frame(0U, image, sizeof(image), NULL) != 0);
}

static void test_image_check(void)
{
    static uint8_t image[OTA_PROTO_MAX_IMAGE_SIZE];
    uint8_t small[64];
    uint16_t crc;
    uint16_t bad_crc;

    build_image(small, sizeof(small));
    crc = crc16_ccitt(small, (uint16_t)sizeof(small));
    CHECK(ota_proto_check_image(small, sizeof(small), crc) == OTA_PROTO_ERR_OK);
    bad_crc = (uint16_t)(crc ^ 0xFFFFU);
    CHECK(ota_proto_check_image(small, sizeof(small), bad_crc) == OTA_PROTO_ERR_CRC);

    /* 向量表非法优先返回 VECTOR */
    put_le32(&small[0], 0x1FFFFFFCU);
    CHECK(ota_proto_check_image(small, sizeof(small), crc) == OTA_PROTO_ERR_VECTOR);
    put_le32(&small[0], 0x20005004UL);
    CHECK(ota_proto_check_image(small, sizeof(small), crc) == OTA_PROTO_ERR_VECTOR);
    put_le32(&small[0], 0x20004002UL);
    CHECK(ota_proto_check_image(small, sizeof(small), crc) == OTA_PROTO_ERR_VECTOR);
    put_le32(&small[0], 0x20005000UL);
    CHECK(ota_proto_check_image(small, sizeof(small), crc) == OTA_PROTO_ERR_CRC);
    put_le32(&small[0], 0x20004000UL);

    put_le32(&small[4], 0x08002FFDUL);
    CHECK(ota_proto_check_image(small, sizeof(small), crc) == OTA_PROTO_ERR_VECTOR);
    put_le32(&small[4], 0x08009000UL);
    CHECK(ota_proto_check_image(small, sizeof(small), crc) == OTA_PROTO_ERR_VECTOR);
    put_le32(&small[4], 0x08003100UL);
    CHECK(ota_proto_check_image(small, sizeof(small), crc) == OTA_PROTO_ERR_VECTOR);
    put_le32(&small[4], 0x08003001UL);
    CHECK(ota_proto_check_image(small, sizeof(small), crc) == OTA_PROTO_ERR_CRC);
    put_le32(&small[4], 0x08008FFDUL);
    CHECK(ota_proto_check_image(small, sizeof(small), crc) == OTA_PROTO_ERR_CRC);

    /* 参数/长度边界 */
    CHECK(ota_proto_check_image(NULL, sizeof(small), crc) == OTA_PROTO_ERR_BAD_PARAM);
    CHECK(ota_proto_check_image(small, 0U, crc) == OTA_PROTO_ERR_BAD_PARAM);
    CHECK(ota_proto_check_image(small, OTA_PROTO_MAX_IMAGE_SIZE + 1U, crc) ==
          OTA_PROTO_ERR_BAD_PARAM);
    CHECK(ota_proto_check_image(small, 4U, crc) == OTA_PROTO_ERR_VECTOR);

    /* 24KB 最大镜像 */
    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    CHECK(ota_proto_check_image(image, sizeof(image), crc) == OTA_PROTO_ERR_OK);
}

/* ---------------- 模拟双端传输（窗口 8，含丢帧/重复/乱序/CRC 失败） ---------------- */

#define SIM_IMAGE_SIZE 103U /* 奇数长度，最后一帧只有 1 字节 */
#define SIM_MAX_FRAMES 18U

typedef struct {
    uint8_t buf[SIM_IMAGE_SIZE];
    uint32_t size;
    uint16_t expected_crc;
    uint16_t expected_seq;
    uint16_t last_acked;
    uint8_t receiving;
} sim_rx_t;

static void sim_rx_init(sim_rx_t *rx)
{
    memset(rx, 0, sizeof(*rx));
    memset(rx->buf, 0xFF, sizeof(rx->buf));
}

static int sim_rx_ctrl(sim_rx_t *rx, const uint8_t frame[OTA_PROTO_FRAME_DLC],
                       uint8_t ack_out[OTA_PROTO_FRAME_DLC])
{
    ota_proto_ctrl_t ctrl;
    ota_proto_ack_t ack;
    int result;

    if (ota_proto_decode_ctrl(frame, OTA_PROTO_FRAME_DLC, &ctrl) != 0) {
        return -1;
    }
    memset(&ack, 0, sizeof(ack));
    ack.err = (uint8_t)OTA_PROTO_ERR_OK;

    if (ctrl.cmd == OTA_PROTO_CMD_START) {
        if (rx->receiving != 0U) {
            ack.type = OTA_PROTO_ACK_NACK;
            ack.err = (uint8_t)OTA_PROTO_ERR_BUSY;
            ack.seq = 0U;
        } else if (ctrl.size > sizeof(rx->buf)) {
            ack.type = OTA_PROTO_ACK_NACK;
            ack.err = (uint8_t)OTA_PROTO_ERR_BAD_PARAM;
            ack.seq = 0U;
        } else {
            memset(rx->buf, 0xFF, sizeof(rx->buf));
            rx->size = ctrl.size;
            rx->expected_crc = ctrl.crc16;
            rx->expected_seq = 0U;
            rx->last_acked = 0U;
            rx->receiving = 1U;
            ack.type = OTA_PROTO_ACK_ACK;
            ack.seq = 0U;
        }
    } else if (ctrl.cmd == OTA_PROTO_CMD_END) {
        if (rx->receiving == 0U) {
            result = OTA_PROTO_ERR_IDLE;
        } else if (rx->expected_seq != ota_proto_frame_count(rx->size)) {
            result = OTA_PROTO_ERR_SEQ;
        } else {
            result = ota_proto_check_image(rx->buf, rx->size, rx->expected_crc);
        }
        rx->receiving = 0U;
        ack.type = OTA_PROTO_ACK_DONE;
        ack.err = (uint8_t)result;
        ack.seq = 0U;
    } else {
        rx->receiving = 0U;
        ack.type = OTA_PROTO_ACK_ACK;
        ack.seq = 0U;
    }
    return ota_proto_encode_ack(&ack, ack_out);
}

static int sim_rx_data(sim_rx_t *rx, const uint8_t frame[OTA_PROTO_FRAME_DLC],
                       uint8_t ack_out[OTA_PROTO_FRAME_DLC])
{
    ota_proto_data_t data;
    ota_proto_ack_t ack;
    uint8_t frame_len;
    uint32_t offset;

    if (ota_proto_decode_data(frame, OTA_PROTO_FRAME_DLC, &data) != 0) {
        return -1;
    }
    memset(&ack, 0, sizeof(ack));
    ack.err = (uint8_t)OTA_PROTO_ERR_OK;

    if (rx->receiving == 0U) {
        ack.type = OTA_PROTO_ACK_NACK;
        ack.err = (uint8_t)OTA_PROTO_ERR_IDLE;
        ack.seq = 0U;
    } else if (data.seq < rx->expected_seq) {
        ack.type = OTA_PROTO_ACK_ACK; /* 重复帧：幂等 ACK 最后按序序号 */
        ack.seq = rx->last_acked;
    } else if (data.seq == rx->expected_seq) {
        frame_len = ota_proto_frame_size(rx->size, data.seq);
        offset = ota_proto_frame_offset(data.seq);
        if (frame_len == 0U) {
            ack.type = OTA_PROTO_ACK_NACK;
            ack.err = (uint8_t)OTA_PROTO_ERR_SEQ;
            ack.seq = rx->expected_seq;
        } else {
            memcpy(&rx->buf[offset], data.data, frame_len);
            rx->last_acked = data.seq;
            rx->expected_seq++;
            ack.type = OTA_PROTO_ACK_ACK;
            ack.seq = data.seq;
        }
    } else {
        ack.type = OTA_PROTO_ACK_NACK;
        ack.err = (uint8_t)OTA_PROTO_ERR_SEQ;
        ack.seq = rx->expected_seq;
    }
    return ota_proto_encode_ack(&ack, ack_out);
}

static int encode_ctrl_for_test(uint8_t cmd, uint16_t size, uint16_t crc,
                                uint8_t ver_major, uint8_t ver_minor,
                                uint8_t ver_patch,
                                uint8_t frame[OTA_PROTO_FRAME_DLC])
{
    ota_proto_ctrl_t ctrl;

    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.cmd = cmd;
    ctrl.size = size;
    ctrl.crc16 = crc;
    ctrl.ver_major = ver_major;
    ctrl.ver_minor = ver_minor;
    ctrl.ver_patch = ver_patch;
    return ota_proto_encode_ctrl(&ctrl, frame);
}

static int send_data_to_rx(sim_rx_t *rx, uint16_t seq, const uint8_t *image,
                           uint32_t image_size, uint8_t ack_out[OTA_PROTO_FRAME_DLC])
{
    ota_proto_data_t data;
    uint8_t frame[OTA_PROTO_FRAME_DLC];

    if (ota_proto_make_data_frame(seq, image, image_size, &data) != 0) {
        return -1;
    }
    if (ota_proto_encode_data(&data, frame) != 0) {
        return -1;
    }
    return sim_rx_data(rx, frame, ack_out);
}

static void test_simulated_transfer(void)
{
    uint8_t image[SIM_IMAGE_SIZE];
    uint16_t image_crc;
    uint16_t total;
    sim_rx_t rx;
    uint8_t frame[OTA_PROTO_FRAME_DLC];
    uint8_t ack_frame[OTA_PROTO_FRAME_DLC];
    ota_proto_ack_t ack;
    uint16_t base = 0U;
    uint16_t next = 0U;
    uint8_t attempts[SIM_MAX_FRAMES];
    int guard = 0;
    int progressed;
    uint16_t seq;

    build_image(image, sizeof(image));
    image_crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    total = ota_proto_frame_count(sizeof(image));
    CHECK(total == SIM_MAX_FRAMES);
    CHECK(ota_proto_frame_size(sizeof(image), total - 1U) == 1U);

    /* START 正常接受，重复 START 返回 BUSY */
    sim_rx_init(&rx);
    CHECK(encode_ctrl_for_test(OTA_PROTO_CMD_START, (uint16_t)sizeof(image),
                               image_crc, 0U, 3U, 0U, frame) == 0);
    CHECK(sim_rx_ctrl(&rx, frame, ack_frame) == 0);
    CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
    CHECK(ack.type == OTA_PROTO_ACK_ACK && ack.err == 0U && ack.seq == 0U);
    CHECK(rx.receiving == 1U && rx.expected_seq == 0U);
    CHECK(sim_rx_ctrl(&rx, frame, ack_frame) == 0);
    CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
    CHECK(ack.type == OTA_PROTO_ACK_NACK && ack.err == (uint8_t)OTA_PROTO_ERR_BUSY);

    /* 发送窗口循环：首次丢失 seq=4/7，seq=2 重复投递，窗口 8 */
    memset(attempts, 0, sizeof(attempts));
    while (base < total && guard++ < 1000) {
        int batch = 0;

        progressed = 0;
        while (next < total &&
               next < (uint16_t)(base + OTA_PROTO_WINDOW_SIZE) &&
               batch < (int)OTA_PROTO_WINDOW_SIZE) {
            uint8_t drop;
            uint8_t duplicate;

            seq = next;
            next++;
            batch++;
            attempts[seq]++;
            drop = (uint8_t)(((seq == 4U || seq == 7U) && attempts[seq] == 1U) ? 1U : 0U);
            if (drop != 0U) {
                continue; /* 模拟数据帧丢失 */
            }
            duplicate = (uint8_t)((seq == 2U && attempts[seq] == 1U) ? 1U : 0U);
            do {
                CHECK(send_data_to_rx(&rx, seq, image, sizeof(image), ack_frame) == 0);
                CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
                if (ack.type == OTA_PROTO_ACK_ACK) {
                    if ((uint16_t)(ack.seq + 1U) > base) {
                        base = (uint16_t)(ack.seq + 1U);
                    }
                    progressed = 1;
                } else if (ack.type == OTA_PROTO_ACK_NACK) {
                    CHECK(ack.err == (uint8_t)OTA_PROTO_ERR_SEQ);
                    CHECK(ack.seq == base);
                    next = ack.seq; /* 模拟网关从 expected_seq 重传 */
                    progressed = 1;
                    duplicate = 0U;
                    break;
                } else {
                    CHECK(0);
                    duplicate = 0U;
                }
                duplicate = 0U;
            } while (duplicate != 0U);
            if (ack.type == OTA_PROTO_ACK_NACK) {
                break;
            }
        }
        if (progressed == 0) {
            next = base; /* 模拟 ACK 超时后从最后确认处重传 */
        }
    }
    CHECK(guard < 1000);
    CHECK(base == total);
    CHECK(attempts[4] == 2U);
    CHECK(attempts[7] == 2U);
    CHECK(memcmp(rx.buf, image, sizeof(image)) == 0);

    /* END 校验成功 */
    CHECK(encode_ctrl_for_test(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, frame) == 0);
    CHECK(sim_rx_ctrl(&rx, frame, ack_frame) == 0);
    CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
    CHECK(ack.type == OTA_PROTO_ACK_DONE && ack.err == (uint8_t)OTA_PROTO_ERR_OK);
    CHECK(rx.receiving == 0U);

    /* 如果 START 携带错误 CRC，END 必须返回 CRC 错误 */
    sim_rx_init(&rx);
    CHECK(encode_ctrl_for_test(OTA_PROTO_CMD_START, (uint16_t)sizeof(image),
                               (uint16_t)(image_crc ^ 0xFFFFU), 0U, 3U, 0U,
                               frame) == 0);
    CHECK(sim_rx_ctrl(&rx, frame, ack_frame) == 0);
    CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
    CHECK(ack.type == OTA_PROTO_ACK_ACK && ack.err == 0U);
    for (seq = 0U; seq < total; seq++) {
        CHECK(send_data_to_rx(&rx, seq, image, sizeof(image), ack_frame) == 0);
        CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
        CHECK(ack.type == OTA_PROTO_ACK_ACK && ack.err == 0U && ack.seq == seq);
    }
    CHECK(encode_ctrl_for_test(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, frame) == 0);
    CHECK(sim_rx_ctrl(&rx, frame, ack_frame) == 0);
    CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
    CHECK(ack.type == OTA_PROTO_ACK_DONE && ack.err == (uint8_t)OTA_PROTO_ERR_CRC);

    /* 未在接收状态收到 DATA / 过大 START / ABORT 后 DATA 均按协议拒绝 */
    sim_rx_init(&rx);
    CHECK(send_data_to_rx(&rx, 0U, image, sizeof(image), ack_frame) == 0);
    CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
    CHECK(ack.type == OTA_PROTO_ACK_NACK && ack.err == (uint8_t)OTA_PROTO_ERR_IDLE);

    CHECK(encode_ctrl_for_test(OTA_PROTO_CMD_START, (uint16_t)(sizeof(image) + 1U),
                               image_crc, 0U, 3U, 0U, frame) == 0);
    CHECK(sim_rx_ctrl(&rx, frame, ack_frame) == 0);
    CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
    CHECK(ack.type == OTA_PROTO_ACK_NACK &&
          ack.err == (uint8_t)OTA_PROTO_ERR_BAD_PARAM);

    CHECK(encode_ctrl_for_test(OTA_PROTO_CMD_START, (uint16_t)sizeof(image),
                               image_crc, 0U, 3U, 0U, frame) == 0);
    CHECK(sim_rx_ctrl(&rx, frame, ack_frame) == 0);
    CHECK(rx.receiving == 1U);
    CHECK(encode_ctrl_for_test(OTA_PROTO_CMD_ABORT, 0U, 0U, 0U, 0U, 0U, frame) == 0);
    CHECK(sim_rx_ctrl(&rx, frame, ack_frame) == 0);
    CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
    CHECK(ack.type == OTA_PROTO_ACK_ACK && ack.err == 0U);
    CHECK(rx.receiving == 0U);
    CHECK(send_data_to_rx(&rx, 0U, image, sizeof(image), ack_frame) == 0);
    CHECK(ota_proto_decode_ack(ack_frame, OTA_PROTO_FRAME_DLC, &ack) == 0);
    CHECK(ack.type == OTA_PROTO_ACK_NACK && ack.err == (uint8_t)OTA_PROTO_ERR_IDLE);
}

int main(void)
{
    test_can_id();
    test_ctrl_codec();
    test_data_codec();
    test_ack_codec();
    test_frame_helpers();
    test_image_check();
    test_simulated_transfer();

    if (failures == 0) {
        printf("W4 HOST TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W4 HOST TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
