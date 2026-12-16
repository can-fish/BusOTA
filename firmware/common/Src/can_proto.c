#include "can_proto.h"

#include "crc16.h"

#include <stddef.h>

#define CAN_PROTO_NODE_ID_RESERVED 0xFFU

int can_proto_encode_heartbeat(const can_proto_heartbeat_t *hb,
                               uint8_t data[CAN_PROTO_HEARTBEAT_DLC])
{
    uint16_t crc;

    if (hb == NULL || data == NULL) {
        return -1;
    }
    if (hb->node_id == CAN_PROTO_NODE_ID_RESERVED) {
        return -1;
    }

    data[0] = hb->node_id;
    data[1] = hb->fw_major;
    data[2] = hb->fw_minor;
    data[3] = hb->fw_patch;
    data[4] = hb->state;
    data[5] = hb->seq;

    crc = crc16_ccitt(data, CAN_PROTO_HEARTBEAT_DATA_LEN);
    data[6] = (uint8_t)(crc & 0xFFU);
    data[7] = (uint8_t)((crc >> 8) & 0xFFU);

    return 0;
}

int can_proto_decode_heartbeat(const uint8_t *data, uint8_t dlc,
                               can_proto_heartbeat_t *out)
{
    uint16_t crc_rx;
    uint16_t crc_calc;

    if (data == NULL || out == NULL || dlc != CAN_PROTO_HEARTBEAT_DLC) {
        return -1;
    }

    crc_rx = (uint16_t)((uint16_t)data[6] | ((uint16_t)data[7] << 8));
    crc_calc = crc16_ccitt(data, CAN_PROTO_HEARTBEAT_DATA_LEN);
    if (crc_rx != crc_calc) {
        return -1;
    }

    if (data[0] == CAN_PROTO_NODE_ID_RESERVED) {
        return -1;
    }

    out->node_id = data[0];
    out->fw_major = data[1];
    out->fw_minor = data[2];
    out->fw_patch = data[3];
    out->state = data[4];
    out->seq = data[5];

    return 0;
}
