#include "app_motor.h"

#include "bsp_encoder.h"
#include "main.h"
#include "tim.h"

#define APP_MOTOR_PERIOD_MS 20U
#define APP_MOTOR_PWM_MAX 3599U
#define APP_MOTOR_MIN_DUTY 250U

/* PI 定点参数（Q1000）：起步值，按实测转速响应调参 */
#define APP_MOTOR_KP_MILLI 6000L /* 6.0 PWM / rpm */
#define APP_MOTOR_KI_MILLI 300L  /* 每 20ms 每 rpm 0.3 PWM */
#define APP_MOTOR_INTEGRAL_LIMIT_MILLI \
    ((int32_t)APP_MOTOR_PWM_MAX * 1000L)

static int32_t target_rpm;
static int32_t measured_rpm;
static int32_t integral_milli;
static uint16_t duty;
static uint8_t enabled;
static uint8_t initialized;
static int8_t last_dir;
static uint32_t last_poll_ms;

static void motor_outputs_off(void)
{
    HAL_GPIO_WritePin(MOTOR_AIN1_GPIO_Port, MOTOR_AIN1_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(MOTOR_AIN2_GPIO_Port, MOTOR_AIN2_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin, GPIO_PIN_RESET);
    __HAL_TIM_SET_COMPARE(&htim3, TIM_CHANNEL_1, 0U);
    duty = 0U;
}

void app_motor_init(void)
{
    motor_outputs_off();
    (void)HAL_TIM_PWM_Start(&htim3, TIM_CHANNEL_1);
    bsp_encoder_init();

    target_rpm = (int32_t)BUSOTA_MOTOR_DEFAULT_RPM;
    measured_rpm = 0;
    integral_milli = 0;
    enabled = 0U;
    last_dir = 0;
    last_poll_ms = HAL_GetTick();
    initialized = 1U;

    app_motor_enable();
}

void app_motor_enable(void)
{
    if (initialized == 0U || enabled != 0U) {
        return;
    }
    enabled = 1U;
    integral_milli = 0;
    measured_rpm = 0;
    last_dir = 0;
    last_poll_ms = HAL_GetTick();
    bsp_encoder_reset();
}

void app_motor_disable(void)
{
    if (initialized == 0U) {
        return;
    }
    enabled = 0U;
    integral_milli = 0;
    measured_rpm = 0;
    last_dir = 0;
    motor_outputs_off();
}

void app_motor_poll(uint32_t now_ms)
{
    uint32_t elapsed;
    int16_t delta;
    int32_t target_abs;
    int32_t measured_dir;
    int32_t err;
    int32_t p_milli;
    int32_t next_integral;
    int32_t out_milli;
    int32_t max_milli;
    int8_t dir;
    uint32_t next_duty;

    if (initialized == 0U || enabled == 0U) {
        return;
    }

    elapsed = now_ms - last_poll_ms;
    if ((int32_t)elapsed < (int32_t)APP_MOTOR_PERIOD_MS) {
        return;
    }
    last_poll_ms = now_ms;

    /* 主循环被 Flash 擦写等阻塞过久：丢弃陈旧差值，停机一拍后重新起步 */
    if (elapsed > 200U) {
        (void)bsp_encoder_read_delta();
        integral_milli = 0;
        measured_rpm = 0;
        motor_outputs_off();
        return;
    }

    delta = bsp_encoder_read_delta();
    measured_rpm = bsp_encoder_speed_rpm(delta, elapsed);

    if (target_rpm == 0) {
        integral_milli = 0;
        measured_rpm = 0;
        motor_outputs_off();
        return;
    }

    dir = target_rpm > 0 ? 1 : -1;
    if (dir != last_dir) {
        integral_milli = 0;
        last_dir = dir;
    }

    target_abs = target_rpm > 0 ? target_rpm : -target_rpm;
    measured_dir = dir > 0 ? measured_rpm : -measured_rpm;
    err = target_abs - measured_dir;

    p_milli = APP_MOTOR_KP_MILLI * err;
    next_integral = integral_milli + APP_MOTOR_KI_MILLI * err;
    if (next_integral > APP_MOTOR_INTEGRAL_LIMIT_MILLI) {
        next_integral = APP_MOTOR_INTEGRAL_LIMIT_MILLI;
    } else if (next_integral < -APP_MOTOR_INTEGRAL_LIMIT_MILLI) {
        next_integral = -APP_MOTOR_INTEGRAL_LIMIT_MILLI;
    }

    out_milli = p_milli + next_integral;
    max_milli = APP_MOTOR_INTEGRAL_LIMIT_MILLI;
    /* 抗饱和：输出已经顶到上下限且误差继续同向时，不吸收新的积分 */
    if (!((out_milli > max_milli && err > 0) ||
          (out_milli < 0 && err < 0))) {
        integral_milli = next_integral;
    }

    out_milli = p_milli + integral_milli;
    if (out_milli < 0) {
        out_milli = 0;
    } else if (out_milli > max_milli) {
        out_milli = max_milli;
    }

    next_duty = (uint32_t)(out_milli / 1000L);
    if (next_duty > 0U && next_duty < APP_MOTOR_MIN_DUTY) {
        next_duty = APP_MOTOR_MIN_DUTY;
    }
    if (next_duty > APP_MOTOR_PWM_MAX) {
        next_duty = APP_MOTOR_PWM_MAX;
    }
    duty = (uint16_t)next_duty;

    if (dir > 0) {
        HAL_GPIO_WritePin(MOTOR_AIN1_GPIO_Port, MOTOR_AIN1_Pin, GPIO_PIN_SET);
        HAL_GPIO_WritePin(MOTOR_AIN2_GPIO_Port, MOTOR_AIN2_Pin, GPIO_PIN_RESET);
    } else {
        HAL_GPIO_WritePin(MOTOR_AIN1_GPIO_Port, MOTOR_AIN1_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(MOTOR_AIN2_GPIO_Port, MOTOR_AIN2_Pin, GPIO_PIN_SET);
    }
    __HAL_TIM_SET_COMPARE(&htim3, TIM_CHANNEL_1, duty);
    HAL_GPIO_WritePin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin, GPIO_PIN_SET);
}

int32_t app_motor_rpm(void)
{
    return measured_rpm;
}

uint16_t app_motor_duty(void)
{
    return duty;
}
