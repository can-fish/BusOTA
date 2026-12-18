#include "bsp_encoder.h"

#include "tim.h"

static uint16_t last_cnt;

void bsp_encoder_init(void)
{
    (void)HAL_TIM_Encoder_Start(&htim2, TIM_CHANNEL_ALL);
    bsp_encoder_reset();
}

void bsp_encoder_reset(void)
{
    __HAL_TIM_SET_COUNTER(&htim2, 0U);
    last_cnt = 0U;
}

int16_t bsp_encoder_read_delta(void)
{
    uint16_t cnt = (uint16_t)__HAL_TIM_GET_COUNTER(&htim2);
    int16_t delta = (int16_t)(cnt - last_cnt);

    last_cnt = cnt;
#if BSP_ENCODER_DIR_INVERT
    delta = (int16_t)(-delta);
#endif
    return delta;
}

int32_t bsp_encoder_speed_rpm(int16_t delta, uint32_t period_ms)
{
    if (period_ms == 0U) {
        return 0;
    }
    return ((int32_t)delta * 60000L) /
           ((int32_t)period_ms *
            (int32_t)BSP_ENCODER_COUNTS_PER_REV);
}
