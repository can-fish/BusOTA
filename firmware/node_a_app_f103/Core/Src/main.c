/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "tim.h"
#include "usart.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "can.h"
#include "log.h"
#include "bsp_can.h"
#include "bsp_encoder.h"
#include "app_motor.h"
#include "can_proto.h"
#include "app_node_proto.h"
#include "app_update.h"
#include "app_flash.h"
#include "ota_proto.h"
#include "flash_layout.h"
#include "boot_meta.h"
#include "version.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

/* USER CODE BEGIN PV */

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
static void uart_log_sink(const uint8_t *buf, uint16_t len)
{
  (void)HAL_UART_Transmit(&huart1, (uint8_t *)buf, len, 100U);
}

static int ota_flash_check_b(uint32_t size, uint16_t crc16)
{
  return ota_proto_check_image((const uint8_t *)FLASH_APP_B_START, size, crc16);
}

static int ota_meta_save_b(uint32_t size, uint16_t crc16,
                           uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch)
{
  return app_flash_save_meta_b(size, crc16, ver_major, ver_minor, ver_patch);
}

static void ota_reset_mcu(void)
{
  NVIC_SystemReset();
}

static const app_update_port_t ota_update_port = {
  app_flash_begin_update,
  app_flash_write_b,
  ota_flash_check_b,
  ota_meta_save_b,
  bsp_can_send,
  ota_reset_mcu
};
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */
  SCB->VTOR = 0x08003000U;
  __DSB();
  __ISB();
  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_USART1_UART_Init();
  MX_TIM2_Init();
  MX_TIM3_Init();
  MX_CAN_Init();
  /* USER CODE BEGIN 2 */
  uint32_t next_status_tick;
  uint32_t last_led_tx;
  uint8_t last_ota_state;
  uint32_t ota_ctrl_id = 0U;
  uint8_t trial_pending = 0U;
  uint8_t confirm_failed_logged = 0U;
  uint32_t confirm_tick;
  boot_meta_t boot_meta;
#if defined(BUSOTA_TEST_FAULT_NO_CONFIRM)
  uint32_t boot_tick = HAL_GetTick();
#endif

  log_init(uart_log_sink);

  if (bsp_can_init(BSP_CAN_NORMAL) != 0) {
    log_printf("[BOOT] NODE-A v%u.%u.%u PCLK1=%lu CAN=init failed mode=normal\r\n",
               BUSOTA_FW_VERSION_MAJOR, BUSOTA_FW_VERSION_MINOR,
               BUSOTA_FW_VERSION_PATCH,
               (unsigned long)HAL_RCC_GetPCLK1Freq());
    Error_Handler();
  }
  app_node_proto_init(BUSOTA_NODE_ID_NODE_A,
                      BUSOTA_FW_VERSION_MAJOR,
                      BUSOTA_FW_VERSION_MINOR,
                      BUSOTA_FW_VERSION_PATCH,
                      bsp_can_send,
                      HAL_GetTick());
  app_update_init(&ota_update_port, BUSOTA_NODE_ID_NODE_A, HAL_GetTick());
  (void)ota_proto_can_id(BUSOTA_NODE_ID_NODE_A,
                         OTA_PROTO_CAN_TYPE_CTRL, &ota_ctrl_id);
  app_motor_init();
  last_ota_state = (uint8_t)app_update_state();
  confirm_tick = HAL_GetTick() + APP_FLASH_CONFIRM_DELAY_MS;
  if (boot_meta_load(&boot_meta, NULL) == BOOT_META_OK &&
      boot_meta.boot_target == BOOT_TARGET_A &&
      boot_meta.slot_a_state == BOOT_SLOT_STATE_TRIAL &&
      boot_meta.slot_a_ver_major == BUSOTA_FW_VERSION_MAJOR &&
      boot_meta.slot_a_ver_minor == BUSOTA_FW_VERSION_MINOR &&
      boot_meta.slot_a_ver_patch == BUSOTA_FW_VERSION_PATCH) {
    trial_pending = 1U;
    app_node_proto_set_state((uint8_t)CAN_PROTO_STATE_TRIAL);
    log_printf("[NODE-A] trial pending boot=%u\r\n",
               (unsigned int)boot_meta.trial_boots);
  }
  log_printf("[BOOT] NODE-A v%u.%u.%u PCLK1=%lu CAN=init ok mode=normal id=0x%02X\r\n",
             BUSOTA_FW_VERSION_MAJOR, BUSOTA_FW_VERSION_MINOR,
             BUSOTA_FW_VERSION_PATCH,
             (unsigned long)HAL_RCC_GetPCLK1Freq(),
             (unsigned int)BUSOTA_NODE_ID_NODE_A);

  next_status_tick = HAL_GetTick() + 1000U;
  last_led_tx = 0U;
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    uint32_t now = HAL_GetTick();
    can_frame_t rx_frame;
    const bsp_can_stat_t *stat;
    uint32_t tx_now;
    uint8_t ota_state;

    bsp_can_poll();

    /* 排空接收队列：OTA 帧交给 app_update，其余（如 0x100 心跳）直接丢弃 */
    while (bsp_can_recv(&rx_frame)) {
      /* START 处理会擦除 B 区 Flash 并阻塞 CPU，先把电机停掉 */
      if (rx_frame.id == ota_ctrl_id) {
        app_motor_disable();
      }
      app_update_handle_frame(&rx_frame, now);
    }
    app_update_poll(now);
    ota_state = (uint8_t)app_update_state();
    if (ota_state != last_ota_state) {
      last_ota_state = ota_state;
      log_printf("[NODE-A] OTA state=%u\r\n", (unsigned int)ota_state);
    }

    if (trial_pending != 0U) {
      if ((int32_t)(now - confirm_tick) >= 0 &&
          app_node_proto_tx_count() > 0U) {
        int cret = app_flash_confirm_a(BUSOTA_FW_VERSION_MAJOR,
                                       BUSOTA_FW_VERSION_MINOR,
                                       BUSOTA_FW_VERSION_PATCH);
        if (cret == BOOT_META_OK) {
          trial_pending = 0U;
          app_node_proto_set_state(ota_state == (uint8_t)APP_UPDATE_IDLE
                                       ? (uint8_t)CAN_PROTO_STATE_APP
                                       : (uint8_t)CAN_PROTO_STATE_OTA);
          log_printf("[APP] NODE-A trial confirmed v%u.%u.%u\r\n",
                     BUSOTA_FW_VERSION_MAJOR, BUSOTA_FW_VERSION_MINOR,
                     BUSOTA_FW_VERSION_PATCH);
        } else {
          if (confirm_failed_logged == 0U) {
            confirm_failed_logged = 1U;
            log_printf("[APP] NODE-A trial confirm err=%d\r\n", cret);
          }
          confirm_tick = now + 1000U;
        }
      }
    } else {
      app_node_proto_set_state(ota_state == (uint8_t)APP_UPDATE_IDLE
                                   ? (uint8_t)CAN_PROTO_STATE_APP
                                   : (uint8_t)CAN_PROTO_STATE_OTA);
    }

    if (app_update_state() != APP_UPDATE_IDLE) {
      app_motor_disable();
    } else {
      app_motor_enable();
    }
    app_motor_poll(now);

    app_node_proto_poll(now);

#if defined(BUSOTA_TEST_FAULT_NO_CONFIRM)
    if ((int32_t)(now - boot_tick) >= 300) {
      log_printf("[APP] NODE-A test fault: reset before confirm\r\n");
      NVIC_SystemReset();
    }
#endif

    tx_now = app_node_proto_tx_count();
    if (tx_now != last_led_tx) {
      last_led_tx = tx_now;
      HAL_GPIO_TogglePin(HEARTBEAT_LED_GPIO_Port, HEARTBEAT_LED_Pin);
    }

    if ((int32_t)(now - next_status_tick) >= 0) {
      next_status_tick = now + 1000U;
      stat = bsp_can_stat();
      log_printf("[NODE-A] hb tx=%lu fail=%lu seq=%u rx=%lu err=%lu lec=%u tec=%u rec=%u rpm=%ld duty=%u\r\n",
                 (unsigned long)app_node_proto_tx_count(),
                 (unsigned long)app_node_proto_fail_count(),
                 (unsigned int)app_node_proto_last_seq(),
                 (unsigned long)stat->rx_ok,
                 (unsigned long)stat->err_count,
                 (unsigned int)stat->lec,
                 (unsigned int)stat->tec,
                 (unsigned int)stat->rec,
                 (long)app_motor_rpm(),
                 (unsigned int)app_motor_duty());
    }
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL9;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
  {
    Error_Handler();
  }
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
