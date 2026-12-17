#ifndef BUSOTA_VERSION_H
#define BUSOTA_VERSION_H

#include <stdint.h>

/* 固件版本：v<major>.<minor>.<patch>
 * 默认值供未单独配置的工程使用；节点工程在 CMakeLists.txt 中用同名编译宏覆盖，
 * 使网关与节点版本解耦，便于 W4 编译不同版本节点镜像做 OTA 验收。 */
#ifndef BUSOTA_FW_VERSION_MAJOR
#define BUSOTA_FW_VERSION_MAJOR 0U
#endif
#ifndef BUSOTA_FW_VERSION_MINOR
#define BUSOTA_FW_VERSION_MINOR 2U
#endif
#ifndef BUSOTA_FW_VERSION_PATCH
#define BUSOTA_FW_VERSION_PATCH 0U
#endif

/* CAN 节点 ID：网关 + 节点 A + 节点 B（W2 三节点心跳） */
#define BUSOTA_NODE_ID_GATEWAY 0x00U
#define BUSOTA_NODE_ID_NODE_A  0x01U
#define BUSOTA_NODE_ID_NODE_B  0x02U

#endif /* BUSOTA_VERSION_H */
