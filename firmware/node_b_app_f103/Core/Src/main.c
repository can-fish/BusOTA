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
#include "usart.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stdio.h>
#include "can.h"
#include "i2c.h"
#include "log.h"
#include "bsp_can.h"
#include "bsp_oled.h"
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

static ota_proto_progress_t ui_progress;
static uint8_t ui_progress_seen;
static uint8_t ui_need_render;
static uint8_t oled_ready;

static char progress_node_char(uint8_t active_node)
{
  if (active_node == 1U) {
    return 'A';
  }
  if (active_node == 2U) {
    return 'B';
  }
  return '-';
}

static void ui_render(void)
{
  char line[32];

  if (oled_ready == 0U) {
    return;
  }
  bsp_oled_clear();
  bsp_oled_draw_str(0U, 0U, "BusOTA NODE-B");
  (void)snprintf(line, sizeof(line), "VER V%u.%u.%u",
                 BUSOTA_FW_VERSION_MAJOR, BUSOTA_FW_VERSION_MINOR,
                 BUSOTA_FW_VERSION_PATCH);
  bsp_oled_draw_str(0U, 1U, line);

  if (ui_progress_seen == 0U ||
      ui_progress.state == (uint8_t)OTA_PROTO_PROGRESS_IDLE) {
    bsp_oled_draw_str(0U, 3U, "OTA IDLE");
    return;
  }
  if (ui_progress.state == (uint8_t)OTA_PROTO_PROGRESS_SENDING) {
    if (ui_progress.active_node == 0U) {
      bsp_oled_draw_str(0U, 3U, "OTA PREPARE");
    } else {
      (void)snprintf(line, sizeof(line), "OTA NODE %c %u%%",
                     progress_node_char(ui_progress.active_node),
                     (unsigned int)ui_progress.percent);
      bsp_oled_draw_str(0U, 3U, line);
    }
    bsp_oled_draw_bar(0U, 5U, 100U, ui_progress.percent);
  } else if (ui_progress.state == (uint8_t)OTA_PROTO_PROGRESS_VERIFYING) {
    (void)snprintf(line, sizeof(line), "VERIFY NODE %c",
                   progress_node_char(ui_progress.active_node));
    bsp_oled_draw_str(0U, 3U, line);
    bsp_oled_draw_bar(0U, 5U, 100U, 100U);
  } else if (ui_progress.state == (uint8_t)OTA_PROTO_PROGRESS_DONE) {
    (void)snprintf(line, sizeof(line), "UPGRADE OK V%u.%u.%u",
                   (unsigned int)ui_progress.ver_major,
                   (unsigned int)ui_progress.ver_minor,
                   (unsigned int)ui_progress.ver_patch);
    bsp_oled_draw_str(0U, 3U, line);
    bsp_oled_draw_bar(0U, 5U, 100U, 100U);
  } else {
    (void)snprintf(line, sizeof(line), "OTA ERR %u",
                   (unsigned int)ui_progress.err);
    bsp_oled_draw_str(0U, 3U, line);
  }
}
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
  MX_CAN_Init();
  MX_I2C1_Init();
  /* USER CODE BEGIN 2 */
  uint32_t next_status_tick;
  uint32_t last_led_tx;
  uint8_t last_ota_state;
  uint8_t trial_pending = 0U;
  uint8_t confirm_failed_logged = 0U;
  uint32_t confirm_tick;
  uint32_t oled_retry_tick = 0U;
  boot_meta_t boot_meta;
#if defined(BUSOTA_TEST_FAULT_NO_CONFIRM)
  uint32_t boot_tick = HAL_GetTick();
#endif

  log_init(uart_log_sink);

  if (bsp_can_init(BSP_CAN_NORMAL) != 0) {
    log_printf("[BOOT] NODE-B v%u.%u.%u PCLK1=%lu CAN=init failed mode=normal\r\n",
               BUSOTA_FW_VERSION_MAJOR, BUSOTA_FW_VERSION_MINOR,
               BUSOTA_FW_VERSION_PATCH,
               (unsigned long)HAL_RCC_GetPCLK1Freq());
    Error_Handler();
  }
  app_node_proto_init(BUSOTA_NODE_ID_NODE_B,
                      BUSOTA_FW_VERSION_MAJOR,
                      BUSOTA_FW_VERSION_MINOR,
                      BUSOTA_FW_VERSION_PATCH,
                      bsp_can_send,
                      HAL_GetTick());
  app_update_init(&ota_update_port, BUSOTA_NODE_ID_NODE_B, HAL_GetTick());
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
    log_printf("[NODE-B] trial pending boot=%u\r\n",
               (unsigned int)boot_meta.trial_boots);
  }
  log_printf("[BOOT] NODE-B v%u.%u.%u PCLK1=%lu CAN=init ok mode=normal id=0x%02X\r\n",
             BUSOTA_FW_VERSION_MAJOR, BUSOTA_FW_VERSION_MINOR,
             BUSOTA_FW_VERSION_PATCH,
             (unsigned long)HAL_RCC_GetPCLK1Freq(),
             (unsigned int)BUSOTA_NODE_ID_NODE_B);

  oled_ready = (bsp_oled_init() == 0) ? 1U : 0U;
  if (oled_ready == 0U) {
    oled_retry_tick = HAL_GetTick() + 2000U;
    log_printf("[NODE-B] OLED init failed\r\n");
  }
  ui_need_render = 1U;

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

    /* 排空接收队列：0x7F0 进度广播更新界面，其余 OTA 帧交给 app_update */
    while (bsp_can_recv(&rx_frame)) {
      if (rx_frame.id == OTA_PROTO_CAN_ID_PROGRESS) {
        ota_proto_progress_t progress;
        if (ota_proto_decode_progress(rx_frame.data, rx_frame.dlc,
                                      &progress) == 0) {
          ui_progress = progress;
          ui_progress_seen = 1U;
          ui_need_render = 1U;
        }
      } else {
        app_update_handle_frame(&rx_frame, now);
      }
    }
    app_update_poll(now);
    ota_state = (uint8_t)app_update_state();
    if (ota_state != last_ota_state) {
      last_ota_state = ota_state;
      log_printf("[NODE-B] OTA state=%u\r\n", (unsigned int)ota_state);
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
          log_printf("[APP] NODE-B trial confirmed v%u.%u.%u\r\n",
                     BUSOTA_FW_VERSION_MAJOR, BUSOTA_FW_VERSION_MINOR,
                     BUSOTA_FW_VERSION_PATCH);
        } else {
          if (confirm_failed_logged == 0U) {
            confirm_failed_logged = 1U;
            log_printf("[APP] NODE-B trial confirm err=%d\r\n", cret);
          }
          confirm_tick = now + 1000U;
        }
      }
    } else {
      app_node_proto_set_state(ota_state == (uint8_t)APP_UPDATE_IDLE
                                   ? (uint8_t)CAN_PROTO_STATE_APP
                                   : (uint8_t)CAN_PROTO_STATE_OTA);
    }

    app_node_proto_poll(now);

    if (oled_ready == 0U) {
      if ((int32_t)(now - oled_retry_tick) >= 0) {
        if (bsp_oled_init() == 0) {
          oled_ready = 1U;
          ui_need_render = 1U;
          log_printf("[NODE-B] OLED recovered\r\n");
        } else {
          oled_retry_tick = now + 2000U;
        }
      }
    }
    if (oled_ready != 0U) {
      if (ui_need_render != 0U) {
        ui_render();
        ui_need_render = 0U;
      }
      bsp_oled_poll(now);
    }

#if defined(BUSOTA_TEST_FAULT_NO_CONFIRM)
    if ((int32_t)(now - boot_tick) >= 300) {
      log_printf("[APP] NODE-B test fault: reset before confirm\r\n");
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
      log_printf("[NODE-B] hb tx=%lu fail=%lu seq=%u rx=%lu err=%lu lec=%u tec=%u rec=%u\r\n",
                 (unsigned long)app_node_proto_tx_count(),
                 (unsigned long)app_node_proto_fail_count(),
                 (unsigned int)app_node_proto_last_seq(),
                 (unsigned long)stat->rx_ok,
                 (unsigned long)stat->err_count,
                 (unsigned int)stat->lec,
                 (unsigned int)stat->tec,
                 (unsigned int)stat->rec);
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
