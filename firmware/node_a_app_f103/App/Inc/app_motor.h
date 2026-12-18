#ifndef NODE_A_APP_F103_APP_MOTOR_H
#define NODE_A_APP_F103_APP_MOTOR_H

#include <stdint.h>

#ifndef BUSOTA_MOTOR_DEFAULT_RPM
#define BUSOTA_MOTOR_DEFAULT_RPM 120U
#endif

/* 电机速度闭环：TB6612 + TIM3 PWM + TIM2 编码器。
 * 控制周期 20ms，目标转速由 BUSOTA_MOTOR_DEFAULT_RPM 提供。 */
void app_motor_init(void);
/* 幂等：允许速度环运行，从停机恢复时重置积分与测速基准 */
void app_motor_enable(void);
/* 幂等：立即关闭 PWM/方向/STBY，清积分；用于 OTA 期间停机 */
void app_motor_disable(void);
/* 主循环周期调用：每 20ms 采样编码器并更新 PI 输出 */
void app_motor_poll(uint32_t now_ms);
int32_t app_motor_rpm(void);
uint16_t app_motor_duty(void);

#endif /* NODE_A_APP_F103_APP_MOTOR_H */
