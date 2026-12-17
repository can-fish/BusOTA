#ifndef GATEWAY_F407_APP_UART_H
#define GATEWAY_F407_APP_UART_H

#include <stdint.h>

/* USART1 RX 中断 -> 512B 环形缓冲；供 uart_rx 任务非阻塞读取 */
void app_uart_init(void);
int app_uart_read_byte(uint8_t *out);

#endif /* GATEWAY_F407_APP_UART_H */
