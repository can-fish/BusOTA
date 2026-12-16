#include "app_node_proto.h"

#include "can_proto.h"

#include <stddef.h>

static uint8_t node_id;
static uint8_t fw_major;
static uint8_t fw_minor;
static uint8_t fw_patch;
static uint8_t node_state;
static uint8_t next_seq;
static uint8_t last_seq;
static app_node_send_fn send_fn;
static uint32_t tx_ok_count;
static uint32_t tx_fail_count;
static uint32_t next_send_ms;

void app_node_proto_init(uint8_t id,
                         uint8_t major,
                         uint8_t minor,
                         uint8_t patch,
                         app_node_send_fn fn,
                         uint32_t now_ms)
{
    node_id = id;
    fw_major = major;
    fw_minor = minor;
    fw_patch = patch;
    node_state = (uint8_t)CAN_PROTO_STATE_APP;
    next_seq = 0U;
    last_seq = 0U;
    send_fn = fn;
    tx_ok_count = 0U;
    tx_fail_count = 0U;
    next_send_ms = now_ms;
}

void app_node_proto_poll(uint32_t now_ms)
{
    can_proto_heartbeat_t hb;
    uint8_t data[CAN_PROTO_HEARTBEAT_DLC];

    if ((int32_t)(now_ms - next_send_ms) < 0) {
        return;
    }

    hb.node_id = node_id;
    hb.fw_major = fw_major;
    hb.fw_minor = fw_minor;
    hb.fw_patch = fw_patch;
    hb.state = node_state;
    hb.seq = next_seq;

    if (can_proto_encode_heartbeat(&hb, data) == 0 &&
        send_fn != NULL &&
        send_fn(CAN_PROTO_ID_HEARTBEAT, data, CAN_PROTO_HEARTBEAT_DLC) == 0) {
        tx_ok_count++;
        last_seq = next_seq;
        next_seq++;
    } else {
        tx_fail_count++;
    }

    next_send_ms += APP_NODE_HEARTBEAT_PERIOD_MS;
    /* 主循环长时间阻塞后不补发一串陈旧心跳，直接从当前时刻重新计时 */
    if ((int32_t)(now_ms - next_send_ms) >= 0) {
        next_send_ms = now_ms + APP_NODE_HEARTBEAT_PERIOD_MS;
    }
}

void app_node_proto_set_state(uint8_t state)
{
    node_state = state;
}

uint32_t app_node_proto_tx_count(void)
{
    return tx_ok_count;
}

uint32_t app_node_proto_fail_count(void)
{
    return tx_fail_count;
}

uint8_t app_node_proto_last_seq(void)
{
    return last_seq;
}
