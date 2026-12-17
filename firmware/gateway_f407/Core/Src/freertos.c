/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * File Name          : freertos.c
  * Description        : Code for freertos applications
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
#include "FreeRTOS.h"
#include "task.h"
#include "main.h"
#include "cmsis_os.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <string.h>
#include "usart.h"
#include "bsp_can.h"
#include "app_gateway.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
#define APP_LOG_LINE_LEN    160U
#define APP_LOG_QUEUE_DEPTH 16U

typedef struct {
  uint16_t len;
  char text[APP_LOG_LINE_LEN];
} app_log_item_t;
/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN Variables */
static osMessageQueueId_t log_queue;
/* USER CODE END Variables */
/* Definitions for log */
osThreadId_t logHandle;
const osThreadAttr_t log_attributes = {
  .name = "log",
  .stack_size = 256 * 4,
  .priority = (osPriority_t) osPriorityLow,
};
/* Definitions for uart_rx */
osThreadId_t uart_rxHandle;
const osThreadAttr_t uart_rx_attributes = {
  .name = "uart_rx",
  .stack_size = 256 * 4,
  .priority = (osPriority_t) osPriorityNormal1,
};
/* Definitions for can_tx */
osThreadId_t can_txHandle;
const osThreadAttr_t can_tx_attributes = {
  .name = "can_tx",
  .stack_size = 256 * 4,
  .priority = (osPriority_t) osPriorityAboveNormal1,
};
/* Definitions for ota_sched */
osThreadId_t ota_schedHandle;
const osThreadAttr_t ota_sched_attributes = {
  .name = "ota_sched",
  .stack_size = 256 * 4,
  .priority = (osPriority_t) osPriorityNormal1,
};

/* Private function prototypes -----------------------------------------------*/
/* USER CODE BEGIN FunctionPrototypes */

/* USER CODE END FunctionPrototypes */

void StartTask01(void *argument);
void StartTask02(void *argument);
void StartTask03(void *argument);
void StartTask04(void *argument);

void MX_FREERTOS_Init(void); /* (MISRA C 2004 rule 8.1) */

/**
  * @brief  FreeRTOS initialization
  * @param  None
  * @retval None
  */
void MX_FREERTOS_Init(void) {
  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* USER CODE BEGIN RTOS_MUTEX */
  /* add mutexes, ... */
  /* USER CODE END RTOS_MUTEX */

  /* USER CODE BEGIN RTOS_SEMAPHORES */
  /* add semaphores, ... */
  /* USER CODE END RTOS_SEMAPHORES */

  /* USER CODE BEGIN RTOS_TIMERS */
  /* start timers, add new ones, ... */
  /* USER CODE END RTOS_TIMERS */

  /* USER CODE BEGIN RTOS_QUEUES */
  /* add queues, ... */
  log_queue = osMessageQueueNew(APP_LOG_QUEUE_DEPTH, sizeof(app_log_item_t), NULL);
  /* USER CODE END RTOS_QUEUES */

  /* Create the thread(s) */
  /* creation of log */
  logHandle = osThreadNew(StartTask01, NULL, &log_attributes);

  /* creation of uart_rx */
  uart_rxHandle = osThreadNew(StartTask02, NULL, &uart_rx_attributes);

  /* creation of can_tx */
  can_txHandle = osThreadNew(StartTask03, NULL, &can_tx_attributes);

  /* creation of ota_sched */
  ota_schedHandle = osThreadNew(StartTask04, NULL, &ota_sched_attributes);

  /* USER CODE BEGIN RTOS_THREADS */
  /* add threads, ... */
  /* USER CODE END RTOS_THREADS */

  /* USER CODE BEGIN RTOS_EVENTS */
  /* add events, ... */
  /* USER CODE END RTOS_EVENTS */

}

/* USER CODE BEGIN Header_StartTask01 */
/**
  * @brief  Function implementing the log thread.
  * @param  argument: Not used
  * @retval None
  */
/* USER CODE END Header_StartTask01 */
void StartTask01(void *argument)
{
  /* USER CODE BEGIN StartTask01 */
  app_log_item_t item;
  (void)argument;

  if (log_queue == NULL) {
    for (;;) {
      osDelay(1000U);
    }
  }
  for (;;) {
    if (osMessageQueueGet(log_queue, &item, NULL, osWaitForever) == osOK) {
      (void)HAL_UART_Transmit(&huart1, (uint8_t *)item.text, item.len, 100U);
    }
  }
  /* USER CODE END StartTask01 */
}

/* USER CODE BEGIN Header_StartTask02 */
/**
* @brief Function implementing the uart_rx thread.
* @param argument: Not used
* @retval None
*/
/* USER CODE END Header_StartTask02 */
void StartTask02(void *argument)
{
  /* USER CODE BEGIN StartTask02 */
  (void)argument;
  /* W3 骨架：W4 在此接上位机 USART1 协议解析 */
  for (;;) {
    osDelay(100U);
  }
  /* USER CODE END StartTask02 */
}

/* USER CODE BEGIN Header_StartTask03 */
/**
* @brief Function implementing the can_tx thread.
* @param argument: Not used
* @retval None
*/
/* USER CODE END Header_StartTask03 */
void StartTask03(void *argument)
{
  /* USER CODE BEGIN StartTask03 */
  (void)argument;
  for (;;) {
    uint32_t now = HAL_GetTick();
    can_frame_t rx_frame;
    const bsp_can_stat_t *stat;
    app_gateway_bus_stat_t bus_stat;

    bsp_can_poll();

    while (bsp_can_recv(&rx_frame)) {
      app_gateway_handle_frame(&rx_frame, now);
    }

    stat = bsp_can_stat();
    bus_stat.rx_drop = stat->rx_drop;
    bus_stat.err_count = stat->err_count;
    bus_stat.lec = stat->lec;
    bus_stat.tec = stat->tec;
    bus_stat.rec = stat->rec;
    app_gateway_set_bus_stat(&bus_stat);

    app_gateway_poll(now);

    osDelay(10U);
  }
  /* USER CODE END StartTask03 */
}

/* USER CODE BEGIN Header_StartTask04 */
/**
* @brief Function implementing the ota_sched thread.
* @param argument: Not used
* @retval None
*/
/* USER CODE END Header_StartTask04 */
void StartTask04(void *argument)
{
  /* USER CODE BEGIN StartTask04 */
  (void)argument;
  /* W3 骨架：W4 在此扩展 OTA 调度 */
  for (;;) {
    osDelay(100U);
  }
  /* USER CODE END StartTask04 */
}

/* Private application code --------------------------------------------------*/
/* USER CODE BEGIN Application */
void gateway_log_sink(const uint8_t *buf, uint16_t len)
{
  app_log_item_t item;

  if (buf == NULL || len == 0U) {
    return;
  }
  if (len > APP_LOG_LINE_LEN) {
    len = (uint16_t)APP_LOG_LINE_LEN;
  }

  /* 调度器未运行（启动阶段）时直接同步发送，保证 [BOOT] 日志立即输出 */
  if (log_queue == NULL || osKernelGetState() != osKernelRunning) {
    (void)HAL_UART_Transmit(&huart1, (uint8_t *)buf, len, 100U);
    return;
  }

  item.len = len;
  memcpy(item.text, buf, len);
  if (osMessageQueuePut(log_queue, &item, 0U, 0U) != osOK) {
    /* 队列满则丢弃，不阻塞业务任务 */
  }
}
/* USER CODE END Application */

