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
    /* 可选（W5 续传）：END 响应丢失时检查节点心跳是否已是目标版本；NULL 视为不支持 */
    int (*target_confirmed)(void *ctx, uint8_t node_id,
                            uint8_t ver_major, uint8_t ver_minor,
                            uint8_t ver_patch);
    /* 可选（W5 续传）：链路挂起时清空待发送 CAN 队列；NULL 视为无队列需清理 */
    void (*flush_tx)(void *ctx);
    /* 可选（W7）：向单节点下发进度百分比变化回调（0..100）；NULL 不上报 */
    void (*progress)(void *ctx, uint8_t node_id, uint8_t percent);
} app_ota_tx_io_t;

/* 同步向单个节点执行一次 OTA 下发（START -> 窗口数据帧 -> END），阻塞直到成功/失败/中止。
 * W5 续传：START/DATA/END 阶段 ACK 超时耗尽后进入 WAIT_LINK，每 500ms 重发同参数 START 探测，
 * 插回后以节点回传的 next_seq 为恢复基准继续；END 响应丢失时可通过 target_confirmed 确认。
 * node_id 由调度器按批次目标逐个传入（1=A，2=B）；进度与结果通过 io->log_line 输出，
 * 结束行使用 [OTA] TX ok/err node=<A|B>，批次级 [OTA] DONE 由 app_ota_sched 统一输出。
 * 返回 APP_OTA_TX_OK 或负错误码。 */
int app_ota_tx_run_node(const app_ota_job_t *job, uint8_t node_id,
                        const app_ota_tx_io_t *io);

#endif /* GATEWAY_F407_APP_OTA_TX_H */
