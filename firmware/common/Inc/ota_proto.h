#ifndef BUSOTA_OTA_PROTO_H
#define BUSOTA_OTA_PROTO_H

#include <stdint.h>

#include "flash_layout.h"

/* W4/W5 OTA 公共协议：串口行协议（上位机↔网关）的 CAN 侧帧编解码、节点掩码与镜像校验。
 * 帧格式与字段语义见 docs/04-W4-OTA调试记录.md 与 W5 双节点记录。
 * 本模块不依赖 HAL，可主机单测。 */

#define OTA_PROTO_CAN_ID_BASE 0x700U
#define OTA_PROTO_CAN_ID_STRIDE 0x10U
#define OTA_PROTO_NODE_ID_MIN 1U
#define OTA_PROTO_NODE_ID_MAX 15U

#define OTA_PROTO_FRAME_DLC 8U
#define OTA_PROTO_DATA_BYTES 6U
#define OTA_PROTO_MAX_IMAGE_SIZE FLASH_APP_B_SIZE
#define OTA_PROTO_MAX_FRAMES \
    ((OTA_PROTO_MAX_IMAGE_SIZE + OTA_PROTO_DATA_BYTES - 1U) / OTA_PROTO_DATA_BYTES)
#define OTA_PROTO_MAX_SEQ (OTA_PROTO_MAX_FRAMES - 1U)

/* 网关发送窗口/超时参数（阶段4 调度使用） */
#define OTA_PROTO_WINDOW_SIZE 8U
#define OTA_PROTO_ACK_TIMEOUT_MS 50U
#define OTA_PROTO_MAX_RETRIES 5U

/* 断链挂起后的重连探测参数：每 500ms 重发 START，等待 ACK 200ms */
#define OTA_PROTO_LINK_PROBE_INTERVAL_MS 500U

/* 控制帧命令（0x710 数据区 [0]） */
#define OTA_PROTO_CMD_START 0x01U
#define OTA_PROTO_CMD_END 0x02U
#define OTA_PROTO_CMD_ABORT 0x03U

/* ACK/状态帧类型（0x712 数据区 [0]） */
#define OTA_PROTO_ACK_ACK 0x01U
#define OTA_PROTO_ACK_NACK 0x02U
#define OTA_PROTO_ACK_DONE 0x03U

/* 错误码：用于 0x712 帧 [1]，也作为 ota_proto_check_image 返回值 */
typedef enum {
    OTA_PROTO_ERR_OK = 0x00,
    OTA_PROTO_ERR_BUSY = 0x01,
    OTA_PROTO_ERR_BAD_PARAM = 0x02,
    OTA_PROTO_ERR_FLASH = 0x03,
    OTA_PROTO_ERR_SEQ = 0x04,
    OTA_PROTO_ERR_CRC = 0x05,
    OTA_PROTO_ERR_VECTOR = 0x06,
    OTA_PROTO_ERR_META = 0x07,
    OTA_PROTO_ERR_ABORT = 0x08,
    OTA_PROTO_ERR_IDLE = 0x09
} ota_proto_err_t;

typedef enum {
    OTA_PROTO_CAN_TYPE_CTRL = 0U,
    OTA_PROTO_CAN_TYPE_DATA = 1U,
    OTA_PROTO_CAN_TYPE_ACK = 2U
} ota_proto_can_type_t;

/* 控制帧 0x710：START 使用 size/crc16/ver_*；END/ABORT 这些字段应为 0 */
typedef struct {
    uint8_t cmd;
    uint16_t size;
    uint16_t crc16;
    uint8_t ver_major;
    uint8_t ver_minor;
    uint8_t ver_patch;
} ota_proto_ctrl_t;

/* 数据帧 0x711：[seq_lo, seq_hi, D0..D5] */
typedef struct {
    uint16_t seq;
    uint8_t data[OTA_PROTO_DATA_BYTES];
} ota_proto_data_t;

/* ACK 帧 0x712：[type, err, seq_lo, seq_hi, 0,0,0,0]
 * ACK: 数据期为 acked_seq；START 应答为节点下一期望帧序号 next_seq(0..总帧数)
 * NACK: expected_seq(0..总帧数)；DONE: seq 必须为 0 */
typedef struct {
    uint8_t type;
    uint8_t err;
    uint16_t seq;
} ota_proto_ack_t;

/* 节点掩码：bit0=A，bit1=B（W5 双节点串口协议/调度使用） */
#define OTA_PROTO_NODE_MASK_A 0x01U
#define OTA_PROTO_NODE_MASK_B 0x02U
#define OTA_PROTO_NODE_MASK_ALL (OTA_PROTO_NODE_MASK_A | OTA_PROTO_NODE_MASK_B)

/* W7 网关 -> 广播 OTA 进度帧（供节点 B OLED 显示）：
 * [0] state（ota_proto_progress_state_t）
 * [1] active_node：0=无，1=A，2=B
 * [2] percent：0..100
 * [3] err：错误码（ERROR 时有效）
 * [4] ver_major [5] ver_minor [6] ver_patch
 * [7] node_mask：本次批次目标节点掩码 */
#define OTA_PROTO_CAN_ID_PROGRESS 0x7F0U
#define OTA_PROTO_PROGRESS_DLC OTA_PROTO_FRAME_DLC

typedef enum {
    OTA_PROTO_PROGRESS_IDLE = 0U,
    OTA_PROTO_PROGRESS_SENDING = 1U,
    OTA_PROTO_PROGRESS_VERIFYING = 2U,
    OTA_PROTO_PROGRESS_DONE = 3U,
    OTA_PROTO_PROGRESS_ERROR = 4U
} ota_proto_progress_state_t;

typedef struct {
    uint8_t state;
    uint8_t active_node;
    uint8_t percent;
    uint8_t err;
    uint8_t ver_major;
    uint8_t ver_minor;
    uint8_t ver_patch;
    uint8_t node_mask;
} ota_proto_progress_t;

/* 进度帧编解码：成功返回 0，参数非法返回 -1 */
int ota_proto_encode_progress(const ota_proto_progress_t *progress,
                              uint8_t data[OTA_PROTO_PROGRESS_DLC]);
int ota_proto_decode_progress(const uint8_t *data, uint8_t dlc,
                              ota_proto_progress_t *out);

/* 节点 OTA 三类 CAN ID：0x700 + node_id*0x10 + type
 * node_id 1..15，type 0/1/2；成功返回 0，参数非法返回 -1 */
int ota_proto_can_id(uint8_t node_id, ota_proto_can_type_t type, uint32_t *out_id);

/* 判断 CAN ID 是否为节点 OTA ACK/状态帧；是则返回 0 并输出 node_id，否则返回 -1 */
int ota_proto_is_ack_id(uint32_t id, uint8_t *node_id);

/* node_id -> 节点掩码（A=1 -> 0x01，B=2 -> 0x02，其它 -> 0） */
uint8_t ota_proto_node_mask(uint8_t node_id);

/* 节点掩码 -> 名称："A"/"B"/"AB"，其余返回 "?" */
const char *ota_proto_node_mask_name(uint8_t node_mask);

/* 控制帧编解码：成功返回 0，失败返回 -1。
 * 编码 END/ABORT 时忽略 size/crc/ver 字段并写 0；
 * 解码要求 END/ABORT 其余字节为 0。 */
int ota_proto_encode_ctrl(const ota_proto_ctrl_t *ctrl,
                          uint8_t data[OTA_PROTO_FRAME_DLC]);
int ota_proto_decode_ctrl(const uint8_t *data, uint8_t dlc,
                          ota_proto_ctrl_t *out);

/* 数据帧编解码：seq 范围 0..4095；成功返回 0，失败返回 -1 */
int ota_proto_encode_data(const ota_proto_data_t *frame,
                          uint8_t data[OTA_PROTO_FRAME_DLC]);
int ota_proto_decode_data(const uint8_t *data, uint8_t dlc,
                          ota_proto_data_t *out);

/* ACK/状态帧编解码：成功返回 0，失败返回 -1。
 * 语义校验：ACK err=0；NACK err 为合法非 0 错误码；DONE seq=0；保留字节为 0。 */
int ota_proto_encode_ack(const ota_proto_ack_t *ack,
                         uint8_t data[OTA_PROTO_FRAME_DLC]);
int ota_proto_decode_ack(const uint8_t *data, uint8_t dlc,
                         ota_proto_ack_t *out);

/* 镜像分帧辅助 */
uint16_t ota_proto_frame_count(uint32_t image_size); /* 非法 size 返回 0，最大 4096 */
uint32_t ota_proto_frame_offset(uint16_t seq);       /* seq * 6 */
uint8_t ota_proto_frame_size(uint32_t image_size, uint16_t seq); /* 1..6，越界返回 0 */

/* 从镜像构造一帧数据：拷贝本帧有效字节，其余补 0；成功 0，失败 -1 */
int ota_proto_make_data_frame(uint16_t seq, const uint8_t *image,
                              uint32_t image_size, ota_proto_data_t *out);

/* 校验镜像：size 范围、向量表（MSP/Reset 位于 A 区运行地址窗口）、CRC16。
 * 返回 OTA_PROTO_ERR_OK 或 OTA_PROTO_ERR_BAD_PARAM/CRC/VECTOR。 */
int ota_proto_check_image(const uint8_t *image, uint32_t len,
                          uint16_t expected_crc16);

#endif /* BUSOTA_OTA_PROTO_H */
