#ifndef GATEWAY_F407_BSP_CAN_H
#define GATEWAY_F407_BSP_CAN_H

#include <stdint.h>
#include "can_frame.h"

typedef  enum {
    BSP_CAN_NORMAL = 0,
    BSP_CAN_LOOPBACK = 1
} bsp_can_mode_t;

typedef  struct {
    uint32_t tx_ok;
    uint32_t tx_queue_max;
    uint32_t tx_overflow;
    uint32_t rx_ok;
    uint32_t rx_drop;
    uint32_t err_count;
    uint8_t lec;
    uint8_t tec;
    uint8_t rec;
} bsp_can_stat_t;

int bsp_can_init(bsp_can_mode_t mode);
int bsp_can_set_mode(bsp_can_mode_t mode);
int bsp_can_send(uint32_t id, const uint8_t *data, uint8_t dlc);
/* 清空待发队列并中止 3 个发送邮箱（仅 can_tx 任务调用，用于链路中断恢复） */
int bsp_can_abort_tx(void);
void bsp_can_poll(void);
int bsp_can_recv(can_frame_t *out);
const bsp_can_stat_t *bsp_can_stat(void);


#endif //GATEWAY_F407_BSP_CAN_H
