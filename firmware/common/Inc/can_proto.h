#ifndef BUSOTA_CAN_PROTO_H
#define BUSOTA_CAN_PROTO_H

#include <stdint.h>

#include "can_frame.h"

/* 应用层 CAN 报文 ID（与 README 报文分配一致） */
#define CAN_PROTO_ID_HEARTBEAT 0x100U /* 节点 -> 网关：心跳 + 版本 + 状态，100ms */
#define CAN_PROTO_ID_CONTROL   0x200U /* 网关 -> 节点：控制指令，20ms（后续周使用） */
#define CAN_PROTO_ID_STATUS    0x300U /* 节点 -> 网关：状态上报，50ms（后续周使用） */
#define CAN_PROTO_ID_DIAG_REQ  0x7E0U /* 诊断请求（后续周使用） */
#define CAN_PROTO_ID_DIAG_RSP  0x7E8U /* 诊断响应（后续周使用） */
#define CAN_PROTO_ID_OTA_BASE  0x700U /* OTA 数据块起始 ID（后续周使用） */

#define CAN_PROTO_HEARTBEAT_DLC      8U
#define CAN_PROTO_HEARTBEAT_DATA_LEN 6U /* CRC 之前的负载长度 */

typedef enum {
    CAN_PROTO_STATE_BOOT  = 0U,
    CAN_PROTO_STATE_APP   = 1U,
    CAN_PROTO_STATE_OTA   = 2U,
    CAN_PROTO_STATE_TRIAL = 3U /* W6：新固件试运行未确认，网关不得据此判升级成功 */
} can_proto_state_t;

/* 心跳帧负载布局（DLC = 8，多字节字段小端）：
 * [0] node_id
 * [1] fw_major
 * [2] fw_minor
 * [3] fw_patch
 * [4] state（can_proto_state_t）
 * [5] seq（心跳序号，0..255 回绕）
 * [6] crc16_lo（对 [0]..[5] 计算 CRC-16/CCITT-FALSE）
 * [7] crc16_hi
 */
typedef struct {
    uint8_t node_id;
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t fw_patch;
    uint8_t state;
    uint8_t seq;
} can_proto_heartbeat_t;

/* 成功返回 0，参数非法返回 -1 */
int can_proto_encode_heartbeat(const can_proto_heartbeat_t *hb,
                               uint8_t data[CAN_PROTO_HEARTBEAT_DLC]);
/* 校验 DLC、CRC 与 node_id 保留值；成功返回 0，失败返回 -1 */
int can_proto_decode_heartbeat(const uint8_t *data, uint8_t dlc,
                               can_proto_heartbeat_t *out);

#endif /* BUSOTA_CAN_PROTO_H */
