#ifndef BUSOTA_VERSION_H
#define BUSOTA_VERSION_H

#include <stdint.h>

/* 固件版本：v<major>.<minor>.<patch> */
#define BUSOTA_FW_VERSION_MAJOR 0U
#define BUSOTA_FW_VERSION_MINOR 2U
#define BUSOTA_FW_VERSION_PATCH 0U

/* CAN 节点 ID：网关 + 节点 A + 节点 B（W2 三节点心跳） */
#define BUSOTA_NODE_ID_GATEWAY 0x00U
#define BUSOTA_NODE_ID_NODE_A  0x01U
#define BUSOTA_NODE_ID_NODE_B  0x02U

#endif /* BUSOTA_VERSION_H */
