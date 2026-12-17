#ifndef GATEWAY_F407_APP_OTA_TX_H
#define GATEWAY_F407_APP_OTA_TX_H

#include <stdint.h>

#include "app_ota.h"
#include "can_frame.h"

#define APP_OTA_TX_OK 0
#define APP_OTA_TX_ERR_PARAM (-1)
#define APP_OTA_TX_ERR_SEND (-2)
#define APP_OTA_TX_ERR_START (-3)
#define APP_OTA_TX_ERR_DATA (-4)
#define APP_OTA_TX_ERR_END (-5)
#define APP_OTA_TX_ERR_ABORTED (-6)

typedef struct {
    /* 提交一帧到 can_tx 发送队列；成功返回 0 */
    int (*send_frame)(void *ctx, const can_frame_t *frame);
    /* 阻塞等待一帧节点 ACK；返回 1 收到、0 超时、<0 错误 */
    int (*recv_frame)(void *ctx, can_frame_t *frame, uint32_t timeout_ms);
    /* 主机单测/任务切回：丢弃当前残留 ACK 帧 */
    void (*flush_acks)(void *ctx);
    /* 返回 1 表示上位机请求中止 */
    int (*abort_requested)(void *ctx);
    /* 输出一行已格式化日志（含 \r\n） */
    void (*log_line)(void *ctx, const char *line);
    /* 毫秒时钟（HAL_GetTick 或主机 mock） */
    uint32_t (*now_ms)(void *ctx);
    void *ctx;
} app_ota_tx_io_t;

/* 同步执行一次完整 OTA 下发（START -> 窗口数据帧 -> END），阻塞直到成功/失败/中止。
 * 返回 APP_OTA_TX_OK 或负错误码；进度与结果通过 io->log_line 输出。 */
int app_ota_tx_run(const app_ota_job_t *job, const app_ota_tx_io_t *io);

#endif /* GATEWAY_F407_APP_OTA_TX_H */
