#ifndef GATEWAY_F407_APP_OTA_H
#define GATEWAY_F407_APP_OTA_H

#include <stdint.h>

#include "ota_proto.h"

/* W4 网关 OTA 任务间传递的完整镜像任务描述 */
typedef struct {
    uint8_t node_id;      /* 目标节点 CAN node_id（W4 仅节点 A = 1） */
    uint32_t size;
    uint16_t crc16;
    uint8_t ver_major;
    uint8_t ver_minor;
    uint8_t ver_patch;
    const uint8_t *image; /* 指向静态 24KB 镜像缓存 */
} app_ota_job_t;

#define APP_OTA_NODE_A_ID 1U

/* 控制帧超时：START 等待节点 ACK；END 节点需校验 Flash/写元数据，超时放宽到 1s */
#define APP_OTA_START_TIMEOUT_MS 200U
#define APP_OTA_END_TIMEOUT_MS 1000U

#endif /* GATEWAY_F407_APP_OTA_H */
