#include "can_test.h"

#include "bsp_can.h"
#include "log.h"
#include "stm32f4xx_hal.h"

#define LOOPBACK_CAN_ID 0x6F0U
#define LOOPBACK_TIMEOUT_MS 10000U
#define LOOPBACK_DRAIN_MS 20U

static void make_test_payload(uint16_t seq, uint8_t data[8])
{
    data[0] = (uint8_t)(seq & 0xFFU);
    data[1] = (uint8_t)((seq >> 8) & 0xFFU);

    data[2] = (uint8_t)~data[0];
    data[3] = (uint8_t)~data[1];

    data[4] = 0xA5U;
    data[5] = 0x5AU;

    data[6] = data[0];
    data[7] = data[1];
}

static int check_test_frame(const can_frame_t *frame, uint16_t expected_seq)
{
    if (frame->id != LOOPBACK_CAN_ID) {
        return -1;
    }

    if (frame->dlc != 8U) {
        return -1;
    }

    if (frame->data[0] != (uint8_t)(expected_seq & 0xFFU) ||
        frame->data[1] != (uint8_t)((expected_seq >> 8) & 0xFFU)) {
        return -1;
    }

    if (frame->data[2] != (uint8_t)~frame->data[0] ||
        frame->data[3] != (uint8_t)~frame->data[1]) {
        return -1;
    }

    if (frame->data[4] != 0xA5U ||
        frame->data[5] != 0x5AU) {
        return -1;
    }

    if (frame->data[6] != frame->data[0] ||
        frame->data[7] != frame->data[1]) {
        return -1;
    }

    return 0;
}

int can_test_loopback(uint32_t frames)
{
    can_frame_t frame;
    uint8_t payload[8];

    uint32_t tx_count = 0U;
    uint32_t rx_count = 0U;
    uint32_t bad_count = 0U;

    uint32_t start_tick;
    uint32_t next_send_tick;
    uint32_t drain_until = 0U;

    const bsp_can_stat_t *stat;

    if (frames == 0U || frames > 65536U) {
        log_printf("[LOOP] invalid frames=%lu\r\n",
                   (unsigned long)frames);
        return -1;
    }

    if (bsp_can_init(BSP_CAN_LOOPBACK) != 0) {
        log_printf("[BOOT] GATEWAY v0.1  PCLK1=%lu  CAN=init failed\r\n",
                   (unsigned long)HAL_RCC_GetPCLK1Freq());
        return -1;
    }

    log_printf("[BOOT] GATEWAY v0.1  PCLK1=%lu  CAN=init ok mode=loopback\r\n",
               (unsigned long)HAL_RCC_GetPCLK1Freq());

    log_printf("[LOOP] start frames=%lu mode=silent-loopback\r\n",
               (unsigned long)frames);

    start_tick = HAL_GetTick();
    next_send_tick = start_tick;

    while ((HAL_GetTick() - start_tick) < LOOPBACK_TIMEOUT_MS) {
        uint32_t now = HAL_GetTick();

        bsp_can_poll();

        if (tx_count < frames &&
            (int32_t)(now - next_send_tick) >= 0) {
            make_test_payload((uint16_t)tx_count, payload);

            if (bsp_can_send(LOOPBACK_CAN_ID, payload, 8U) == 0) {
                tx_count++;
                next_send_tick++;
            }
        }

        while (bsp_can_recv(&frame)) {
            if (rx_count < frames) {
                if (check_test_frame(&frame, (uint16_t)rx_count) != 0) {
                    bad_count++;
                }
            } else {
                bad_count++;
            }

            rx_count++;
        }

        if (tx_count == frames && rx_count >= frames) {
            if (drain_until == 0U) {
                drain_until = now + LOOPBACK_DRAIN_MS;
            }

            if ((int32_t)(now - drain_until) >= 0) {
                break;
            }
        }
    }

    stat = bsp_can_stat();

    log_printf(
        "[LOOP] done tx=%lu rx=%lu bad=%lu drop=%lu err=%lu "
        "lec=%u tec=%u rec=%u t=%lums\r\n",
        (unsigned long)stat->tx_ok,
        (unsigned long)rx_count,
        (unsigned long)bad_count,
        (unsigned long)stat->rx_drop,
        (unsigned long)stat->err_count,
        stat->lec,
        stat->tec,
        stat->rec,
        (unsigned long)(HAL_GetTick() - start_tick)
    );

    if (stat->tx_ok == frames &&
        rx_count == frames &&
        bad_count == 0U &&
        stat->rx_drop == 0U &&
        stat->err_count == 0U &&
        stat->lec == 0U &&
        stat->tec == 0U &&
        stat->rec == 0U) {
        log_printf("[LOOP] PASS\r\n");
        return 0;
    }

    log_printf("[LOOP] FAIL\r\n");
    return -1;
}