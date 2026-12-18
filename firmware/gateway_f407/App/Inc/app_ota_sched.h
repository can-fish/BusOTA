#ifndef GATEWAY_F407_APP_OTA_SCHED_H
#define GATEWAY_F407_APP_OTA_SCHED_H

#include <stdint.h>

#include "app_ota.h"
#include "app_ota_tx.h"

#define APP_OTA_SCHED_OK 0
#define APP_OTA_SCHED_ERR_PARAM (-1)
#define APP_OTA_SCHED_ERR_PREFLIGHT (-2)
#define APP_OTA_SCHED_ERR_TX (-3)
#define APP_OTA_SCHED_ERR_VERIFY (-4)
#define APP_OTA_SCHED_ERR_ABORTED (-5)

/* W5 双节点调度端口：
 * - preflight：等待 node_mask 中所有目标节点心跳在线，0 成功、<0 失败
 * - tx_node：向单个节点执行 CAN 下发，返回 APP_OTA_TX_*（生产实现调用 app_ota_tx_run_node）
 * - verify_node：等待节点重启后上报目标版本心跳，0 成功、<0 失败 */
typedef struct {
    int (*preflight)(void *ctx, uint8_t node_mask, uint32_t timeout_ms);
    int (*tx_node)(void *ctx, const app_ota_job_t *job, uint8_t node_id);
    int (*verify_node)(void *ctx, uint8_t node_id,
                       uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch,
                       uint32_t timeout_ms);
    void (*log_line)(void *ctx, const char *line);
    void *ctx;
} app_ota_sched_io_t;

/* 按 A -> B 顺序下发镜像，逐节点等待重启版本校验；任一节点失败立即停止后续节点。
 * 日志：逐节点进度由 app_ota_tx_run_node 输出 [OTA] TX ok/err node=<A|B>；
 * 本函数输出 [OTA] NODE <A|B> DONE ok ver=vX.Y.Z 与批次最终 [OTA] DONE ok|err=... */
int app_ota_sched_run(const app_ota_job_t *job, const app_ota_sched_io_t *io);

#endif /* GATEWAY_F407_APP_OTA_SCHED_H */
