#include "ota_proto.h"

#include "crc16.h"

#include <stddef.h>
#include <string.h>

static uint16_t get_u16(const uint8_t *buf)
{
    return (uint16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
}

static uint32_t get_u32(const uint8_t *buf)
{
    return (uint32_t)buf[0] |
           ((uint32_t)buf[1] << 8) |
           ((uint32_t)buf[2] << 16) |
           ((uint32_t)buf[3] << 24);
}

static void put_u16(uint8_t *buf, uint16_t value)
{
    buf[0] = (uint8_t)(value & 0xFFU);
    buf[1] = (uint8_t)((value >> 8) & 0xFFU);
}

static int image_size_valid(uint32_t size)
{
    return size > 0U && size <= OTA_PROTO_MAX_IMAGE_SIZE;
}

static int err_code_valid(uint8_t err)
{
    return err <= (uint8_t)OTA_PROTO_ERR_IDLE;
}

static int ack_fields_valid(uint8_t type, uint8_t err, uint16_t seq)
{
    /* ACK/NACK 的 seq 在续传语义下表示 next_seq/expected_seq，允许等于总帧数 4096；
     * 数据帧 seq 仍然限制在 0..4095（OTA_PROTO_MAX_SEQ）。 */
    if (type == OTA_PROTO_ACK_ACK) {
        return err == (uint8_t)OTA_PROTO_ERR_OK && seq <= OTA_PROTO_MAX_FRAMES;
    }
    if (type == OTA_PROTO_ACK_NACK) {
        return err_code_valid(err) && err != (uint8_t)OTA_PROTO_ERR_OK &&
               seq <= OTA_PROTO_MAX_FRAMES;
    }
    if (type == OTA_PROTO_ACK_DONE) {
        return err_code_valid(err) && seq == 0U;
    }
    return 0;
}

int ota_proto_can_id(uint8_t node_id, ota_proto_can_type_t type, uint32_t *out_id)
{
    if (out_id == NULL) {
        return -1;
    }
    if (node_id < OTA_PROTO_NODE_ID_MIN || node_id > OTA_PROTO_NODE_ID_MAX) {
        return -1;
    }
    if (type != OTA_PROTO_CAN_TYPE_CTRL &&
        type != OTA_PROTO_CAN_TYPE_DATA &&
        type != OTA_PROTO_CAN_TYPE_ACK) {
        return -1;
    }
    *out_id = OTA_PROTO_CAN_ID_BASE +
              ((uint32_t)node_id * OTA_PROTO_CAN_ID_STRIDE) +
              (uint32_t)type;
    return 0;
}

int ota_proto_is_ack_id(uint32_t id, uint8_t *node_id)
{
    uint8_t node;

    for (node = OTA_PROTO_NODE_ID_MIN; node <= OTA_PROTO_NODE_ID_MAX; node++) {
        uint32_t ack_id;

        if (ota_proto_can_id(node, OTA_PROTO_CAN_TYPE_ACK, &ack_id) == 0 &&
            id == ack_id) {
            if (node_id != NULL) {
                *node_id = node;
            }
            return 0;
        }
    }
    return -1;
}

uint8_t ota_proto_node_mask(uint8_t node_id)
{
    if (node_id == 1U) {
        return OTA_PROTO_NODE_MASK_A;
    }
    if (node_id == 2U) {
        return OTA_PROTO_NODE_MASK_B;
    }
    return 0U;
}

const char *ota_proto_node_mask_name(uint8_t node_mask)
{
    if (node_mask == OTA_PROTO_NODE_MASK_A) {
        return "A";
    }
    if (node_mask == OTA_PROTO_NODE_MASK_B) {
        return "B";
    }
    if (node_mask == OTA_PROTO_NODE_MASK_ALL) {
        return "AB";
    }
    return "?";
}

int ota_proto_encode_ctrl(const ota_proto_ctrl_t *ctrl,
                          uint8_t data[OTA_PROTO_FRAME_DLC])
{
    uint32_t i;

    if (ctrl == NULL || data == NULL) {
        return -1;
    }
    if (ctrl->cmd != OTA_PROTO_CMD_START &&
        ctrl->cmd != OTA_PROTO_CMD_END &&
        ctrl->cmd != OTA_PROTO_CMD_ABORT) {
        return -1;
    }
    if (ctrl->cmd == OTA_PROTO_CMD_START && !image_size_valid(ctrl->size)) {
        return -1;
    }

    for (i = 0U; i < OTA_PROTO_FRAME_DLC; i++) {
        data[i] = 0U;
    }
    data[0] = ctrl->cmd;
    if (ctrl->cmd == OTA_PROTO_CMD_START) {
        put_u16(&data[1], ctrl->size);
        put_u16(&data[3], ctrl->crc16);
        data[5] = ctrl->ver_major;
        data[6] = ctrl->ver_minor;
        data[7] = ctrl->ver_patch;
    }
    return 0;
}

int ota_proto_decode_ctrl(const uint8_t *data, uint8_t dlc,
                          ota_proto_ctrl_t *out)
{
    uint32_t i;

    if (data == NULL || out == NULL || dlc != OTA_PROTO_FRAME_DLC) {
        return -1;
    }
    if (data[0] != OTA_PROTO_CMD_START &&
        data[0] != OTA_PROTO_CMD_END &&
        data[0] != OTA_PROTO_CMD_ABORT) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    out->cmd = data[0];
    if (data[0] == OTA_PROTO_CMD_START) {
        out->size = get_u16(&data[1]);
        if (!image_size_valid(out->size)) {
            return -1;
        }
        out->crc16 = get_u16(&data[3]);
        out->ver_major = data[5];
        out->ver_minor = data[6];
        out->ver_patch = data[7];
    } else {
        for (i = 1U; i < OTA_PROTO_FRAME_DLC; i++) {
            if (data[i] != 0U) {
                return -1;
            }
        }
    }
    return 0;
}

int ota_proto_encode_data(const ota_proto_data_t *frame,
                          uint8_t data[OTA_PROTO_FRAME_DLC])
{
    if (frame == NULL || data == NULL) {
        return -1;
    }
    if (frame->seq > OTA_PROTO_MAX_SEQ) {
        return -1;
    }
    put_u16(&data[0], frame->seq);
    memcpy(&data[2], frame->data, OTA_PROTO_DATA_BYTES);
    return 0;
}

int ota_proto_decode_data(const uint8_t *data, uint8_t dlc,
                          ota_proto_data_t *out)
{
    if (data == NULL || out == NULL || dlc != OTA_PROTO_FRAME_DLC) {
        return -1;
    }
    out->seq = get_u16(&data[0]);
    if (out->seq > OTA_PROTO_MAX_SEQ) {
        return -1;
    }
    memcpy(out->data, &data[2], OTA_PROTO_DATA_BYTES);
    return 0;
}

int ota_proto_encode_ack(const ota_proto_ack_t *ack,
                         uint8_t data[OTA_PROTO_FRAME_DLC])
{
    uint32_t i;

    if (ack == NULL || data == NULL) {
        return -1;
    }
    if (!ack_fields_valid(ack->type, ack->err, ack->seq)) {
        return -1;
    }
    for (i = 0U; i < OTA_PROTO_FRAME_DLC; i++) {
        data[i] = 0U;
    }
    data[0] = ack->type;
    data[1] = ack->err;
    put_u16(&data[2], ack->seq);
    return 0;
}

int ota_proto_decode_ack(const uint8_t *data, uint8_t dlc,
                         ota_proto_ack_t *out)
{
    uint32_t i;

    if (data == NULL || out == NULL || dlc != OTA_PROTO_FRAME_DLC) {
        return -1;
    }
    if (!ack_fields_valid(data[0], data[1], get_u16(&data[2]))) {
        return -1;
    }
    for (i = 4U; i < OTA_PROTO_FRAME_DLC; i++) {
        if (data[i] != 0U) {
            return -1;
        }
    }
    out->type = data[0];
    out->err = data[1];
    out->seq = get_u16(&data[2]);
    return 0;
}

static int progress_fields_valid(uint8_t state, uint8_t active_node,
                                 uint8_t percent, uint8_t node_mask)
{
    if (state > (uint8_t)OTA_PROTO_PROGRESS_ERROR) {
        return 0;
    }
    if (active_node > 2U || percent > 100U) {
        return 0;
    }
    if ((node_mask & (uint8_t)~OTA_PROTO_NODE_MASK_ALL) != 0U) {
        return 0;
    }
    return 1;
}

int ota_proto_encode_progress(const ota_proto_progress_t *progress,
                              uint8_t data[OTA_PROTO_PROGRESS_DLC])
{
    if (progress == NULL || data == NULL) {
        return -1;
    }
    if (!progress_fields_valid(progress->state, progress->active_node,
                               progress->percent, progress->node_mask)) {
        return -1;
    }
    data[0] = progress->state;
    data[1] = progress->active_node;
    data[2] = progress->percent;
    data[3] = progress->err;
    data[4] = progress->ver_major;
    data[5] = progress->ver_minor;
    data[6] = progress->ver_patch;
    data[7] = progress->node_mask;
    return 0;
}

int ota_proto_decode_progress(const uint8_t *data, uint8_t dlc,
                              ota_proto_progress_t *out)
{
    if (data == NULL || out == NULL || dlc != OTA_PROTO_PROGRESS_DLC) {
        return -1;
    }
    if (!progress_fields_valid(data[0], data[1], data[2], data[7])) {
        return -1;
    }
    out->state = data[0];
    out->active_node = data[1];
    out->percent = data[2];
    out->err = data[3];
    out->ver_major = data[4];
    out->ver_minor = data[5];
    out->ver_patch = data[6];
    out->node_mask = data[7];
    return 0;
}

uint16_t ota_proto_frame_count(uint32_t image_size)
{
    if (!image_size_valid(image_size)) {
        return 0U;
    }
    return (uint16_t)((image_size + OTA_PROTO_DATA_BYTES - 1U) /
                      OTA_PROTO_DATA_BYTES);
}

uint32_t ota_proto_frame_offset(uint16_t seq)
{
    return (uint32_t)seq * OTA_PROTO_DATA_BYTES;
}

uint8_t ota_proto_frame_size(uint32_t image_size, uint16_t seq)
{
    uint32_t offset;
    uint32_t remain;

    if (seq >= ota_proto_frame_count(image_size)) {
        return 0U;
    }
    offset = ota_proto_frame_offset(seq);
    remain = image_size - offset;
    return (uint8_t)(remain > OTA_PROTO_DATA_BYTES
                         ? OTA_PROTO_DATA_BYTES
                         : remain);
}

int ota_proto_make_data_frame(uint16_t seq, const uint8_t *image,
                              uint32_t image_size, ota_proto_data_t *out)
{
    uint8_t frame_size;
    uint32_t offset;

    if (image == NULL || out == NULL) {
        return -1;
    }
    frame_size = ota_proto_frame_size(image_size, seq);
    if (frame_size == 0U) {
        return -1;
    }
    offset = ota_proto_frame_offset(seq);
    memset(out, 0, sizeof(*out));
    out->seq = seq;
    memcpy(out->data, &image[offset], frame_size);
    return 0;
}

int ota_proto_check_image(const uint8_t *image, uint32_t len,
                          uint16_t expected_crc16)
{
    uint32_t msp;
    uint32_t reset_vec;

    if (image == NULL || !image_size_valid(len)) {
        return OTA_PROTO_ERR_BAD_PARAM;
    }
    if (len < 8U) {
        return OTA_PROTO_ERR_VECTOR;
    }
    msp = get_u32(&image[0]);
    reset_vec = get_u32(&image[4]);
    if (msp < BOOT_RAM_START || msp > BOOT_RAM_END || (msp & 3U) != 0U) {
        return OTA_PROTO_ERR_VECTOR;
    }
    if (reset_vec < FLASH_APP_A_START || reset_vec >= FLASH_APP_A_END ||
        (reset_vec & 1U) == 0U) {
        return OTA_PROTO_ERR_VECTOR;
    }
    if (crc16_ccitt(image, (uint16_t)len) != expected_crc16) {
        return OTA_PROTO_ERR_CRC;
    }
    return OTA_PROTO_ERR_OK;
}
