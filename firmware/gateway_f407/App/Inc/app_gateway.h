#ifndef GATEWAY_F407_APP_GATEWAY_H
#define GATEWAY_F407_APP_GATEWAY_H

#include <stdint.h>

#include "can_frame.h"

#define APP_GATEWAY_REMOTE_NODES         2U
#define APP_GATEWAY_HEARTBEAT_TIMEOUT_MS 500U
#define APP_GATEWAY_REPORT_PERIOD_MS     1000U

typedef struct {
    uint32_t rx_drop;
    uint32_t err_count;
    uint8_t lec;
    uint8_t tec;
    uint8_t rec;
} app_gateway_bus_stat_t;

typedef struct {
    uint8_t node_id;
    const char *name;
    uint8_t seen;
    uint8_t online;
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t fw_patch;
    uint8_t state;
    uint8_t last_seq;
    uint32_t rx_count;
    uint32_t bad_count;
    uint32_t last_rx_ms;
} app_gateway_node_t;

void app_gateway_init(uint32_t now_ms);
void app_gateway_set_bus_stat(const app_gateway_bus_stat_t *stat);
void app_gateway_handle_frame(const can_frame_t *frame, uint32_t now_ms);
void app_gateway_poll(uint32_t now_ms);

const app_gateway_node_t *app_gateway_node(uint8_t node_id);
uint32_t app_gateway_bad_frames(void);
uint32_t app_gateway_report_count(void);

#endif /* GATEWAY_F407_APP_GATEWAY_H */
