#ifndef NODE_A_APP_F103_BSP_ENCODER_H
#define NODE_A_APP_F103_BSP_ENCODER_H

#include <stdint.h>

/* 310 减速电机编码器参数：先按 11 线 × 1:30 减速填写，实测后校准 */
#define BSP_ENCODER_PPR 11U
#define BSP_ENCODER_GEAR_RATIO 30U
#define BSP_ENCODER_COUNTS_PER_REV \
    (4U * BSP_ENCODER_PPR * BSP_ENCODER_GEAR_RATIO)
#define BSP_ENCODER_DIR_INVERT 0

/* TIM2 编码器模式初始化：清零计数器并记录基准值 */
void bsp_encoder_init(void);
/* 清零计数器与基准值，用于停机/重启测速基准 */
void bsp_encoder_reset(void);
/* 读取自上次调用以来的有符号计数增量（处理 16 位回绕） */
int16_t bsp_encoder_read_delta(void);
/* 由计数增量和采样周期(ms)换算输出轴转速(rpm，带符号) */
int32_t bsp_encoder_speed_rpm(int16_t delta, uint32_t period_ms);

#endif /* NODE_A_APP_F103_BSP_ENCODER_H */
