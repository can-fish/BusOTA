#ifndef GATEWAY_F407_APP_OTA_RX_H
#define GATEWAY_F407_APP_OTA_RX_H

#include <stdint.h>

#include "app_ota.h"

#define APP_OTA_RX_LINE_MAX 320U
#define APP_OTA_RX_LINE_TIMEOUT_MS 1000U
#define APP_OTA_RX_CHUNK_MAX 128U

typedef struct {
    void (*emit_line)(void *ctx, const char *line);
    int (*submit_job)(void *ctx, const app_ota_job_t *job);
    void *ctx;
} app_ota_rx_io_t;

typedef struct {
    uint8_t *image;
    uint32_t image_capacity;
    app_ota_rx_io_t io;

    char line[APP_OTA_RX_LINE_MAX];
    uint16_t line_len;
    uint8_t line_overflow;
    uint32_t line_start_ms;

    uint8_t receiving;
    volatile uint8_t tx_busy;
    volatile uint8_t abort_request;

    uint8_t expected_node_mask; /* OTA_PROTO_NODE_MASK_A / _B / _ALL */
    uint32_t expected_size;
    uint16_t expected_crc;
    uint8_t ver_major;
    uint8_t ver_minor;
    uint8_t ver_patch;
    uint16_t next_seq;
    uint32_t received_bytes;
} app_ota_rx_t;

void app_ota_rx_init(app_ota_rx_t *rx, uint8_t *image, uint32_t image_capacity,
                     const app_ota_rx_io_t *io);

/* 逐字节喂入 USART 行数据；遇 '\n' 组成一行解析（去掉行尾 '\r'） */
void app_ota_rx_feed_byte(app_ota_rx_t *rx, uint8_t byte, uint32_t now_ms);

/* 主循环周期调用：部分行超过 1s 未收完则丢弃并输出 [OTA] ERR line_timeout */
void app_ota_rx_poll(app_ota_rx_t *rx, uint32_t now_ms);

/* 直接处理一行（不含换行；主机单测可直接调用）；返回 0 */
int app_ota_rx_process_line(app_ota_rx_t *rx, const char *line, uint32_t now_ms);

/* ota_sched 任务在 CAN 下发结束（成功或失败）后调用：清 busy/abort 标志 */
void app_ota_rx_tx_finished(app_ota_rx_t *rx);

int app_ota_rx_abort_requested(const app_ota_rx_t *rx);

#endif /* GATEWAY_F407_APP_OTA_RX_H */
