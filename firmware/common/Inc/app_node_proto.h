#ifndef BUSOTA_APP_NODE_PROTO_H
#define BUSOTA_APP_NODE_PROTO_H

#include <stdint.h>

#define APP_NODE_HEARTBEAT_PERIOD_MS 100U

/* 发送回调：由具体工程注入 bsp_can_send，避免 common 模块依赖 HAL */
typedef int (*app_node_send_fn)(uint32_t id, const uint8_t *data, uint8_t dlc);

/* 节点侧应用层协议：当前版本周期发送 0x100 心跳（版本号 + 状态 + 序号） */
void app_node_proto_init(uint8_t node_id,
                         uint8_t fw_major,
                         uint8_t fw_minor,
                         uint8_t fw_patch,
                         app_node_send_fn send_fn,
                         uint32_t now_ms);
void app_node_proto_poll(uint32_t now_ms);
void app_node_proto_set_state(uint8_t state);

uint32_t app_node_proto_tx_count(void);
uint32_t app_node_proto_fail_count(void);
uint8_t app_node_proto_last_seq(void);

#endif /* BUSOTA_APP_NODE_PROTO_H */
