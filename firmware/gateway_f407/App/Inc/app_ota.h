#ifndef GATEWAY_F407_APP_OTA_H
#define GATEWAY_F407_APP_OTA_H

#include <stdint.h>

#include "ota_proto.h"

/* W5 网关 OTA 任务间传递的完整镜像批次描述：
 * 一次串口上传得到一份镜像，node_mask 指定依次下发的目标节点（A=bit0，B=bit1）。 */
typedef struct {
    uint8_t node_mask;    /* OTA_PROTO_NODE_MASK_A / _B / _ALL */
    uint32_t size;
    uint16_t crc16;
    uint8_t ver_major;
    uint8_t ver_minor;
    uint8_t ver_patch;
    const uint8_t *image; /* 指向静态 24KB 镜像缓存 */
} app_ota_job_t;

#define APP_OTA_NODE_A_ID 1U
#define APP_OTA_NODE_B_ID 2U
#define APP_OTA_NODE_MASK_A OTA_PROTO_NODE_MASK_A
#define APP_OTA_NODE_MASK_B OTA_PROTO_NODE_MASK_B
#define APP_OTA_NODE_MASK_ALL OTA_PROTO_NODE_MASK_ALL

/* 控制帧超时：START 等待节点 ACK；END 节点需校验 Flash/写元数据，超时放宽到 1s */
#define APP_OTA_START_TIMEOUT_MS 200U
#define APP_OTA_END_TIMEOUT_MS 1000U

/* 双节点调度：开始下发前等待目标节点心跳上线；下发完成后等待节点重启并上报目标版本 */
#define APP_OTA_PREFLIGHT_TIMEOUT_MS 3000U
#define APP_OTA_VERIFY_TIMEOUT_MS 10000U

/* 断点续传：END 响应丢失后等待节点重启心跳的宽限时间（避免把已升级节点误判为重启回 0） */
#define APP_OTA_END_CONFIRM_GRACE_MS 300U

#endif /* GATEWAY_F407_APP_OTA_H */
