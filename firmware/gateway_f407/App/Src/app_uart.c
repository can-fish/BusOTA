#include "app_uart.h"

#include "main.h"
#include "ringbuf.h"

#include <stddef.h>

#define UART_RX_RING_SIZE 512U

static uint8_t rx_storage[UART_RX_RING_SIZE];
static ringbuf_t rx_ring;

void app_uart_init(void)
{
    rb_init(&rx_ring, rx_storage, UART_RX_RING_SIZE);
    HAL_NVIC_SetPriority(USART1_IRQn, 6U, 0U);
    HAL_NVIC_ClearPendingIRQ(USART1_IRQn);
    HAL_NVIC_EnableIRQ(USART1_IRQn);
    USART1->CR1 |= USART_CR1_RXNEIE;
}

int app_uart_read_byte(uint8_t *out)
{
    if (out == NULL) {
        return 0;
    }
    return rb_read(&rx_ring, out, 1U) == 1U ? 1 : 0;
}

/* USART1 全局中断：仅做字节入环形缓冲，不调用 FreeRTOS API */
void USART1_IRQHandler(void)
{
    uint32_t sr = USART1->SR;

    if ((sr & (USART_SR_RXNE | USART_SR_ORE | USART_SR_FE |
               USART_SR_NE | USART_SR_PE)) != 0U) {
        uint8_t byte = (uint8_t)(USART1->DR & 0xFFU);
        if ((sr & USART_SR_RXNE) != 0U) {
            (void)rb_write(&rx_ring, &byte, 1U);
        }
    }
}
