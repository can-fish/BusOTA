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
#include "log.h"
#include "app_uart.h"
#include "app_ota_rx.h"
#include "app_ota_tx.h"
#include "app_ota_sched.h"
#include "can_proto.h"
#include "ota_proto.h"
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
static osMessageQueueId_t ota_job_queue;
static osMessageQueueId_t ota_tx_queue;
static osMessageQueueId_t ota_ack_queue;
static app_ota_rx_t ota_rx_state;
static uint8_t ota_image_buf[OTA_PROTO_MAX_IMAGE_SIZE];
static volatile uint8_t ota_flush_tx_request;
static const app_ota_job_t *ota_progress_job;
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
  .stack_size = 512 * 4,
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
  .stack_size = 512 * 4,
  .priority = (osPriority_t) osPriorityNormal1,
};

/* Private function prototypes -----------------------------------------------*/
/* USER CODE BEGIN FunctionPrototypes */
static void ota_emit_line(void *ctx, const char *line);
static int ota_submit_job(void *ctx, const app_ota_job_t *job);
static int ota_tx_send(void *ctx, const can_frame_t *frame);
static int ota_tx_recv(void *ctx, can_frame_t *frame, uint32_t timeout_ms);
static void ota_tx_flush_acks(void *ctx);
static int ota_tx_abort_requested(void *ctx);
static void ota_tx_log(void *ctx, const char *line);
static uint32_t ota_now_ms(void *ctx);
static int ota_sched_preflight(void *ctx, uint8_t node_mask, uint32_t timeout_ms);
static int ota_sched_verify_node(void *ctx, uint8_t node_id,
                                 uint8_t ver_major, uint8_t ver_minor,
                                 uint8_t ver_patch, uint32_t timeout_ms);
static int ota_sched_tx_node(void *ctx, const app_ota_job_t *job, uint8_t node_id);
static int ota_tx_target_confirmed(void *ctx, uint8_t node_id,
                                   uint8_t ver_major, uint8_t ver_minor,
                                   uint8_t ver_patch);
static void ota_tx_flush_tx(void *ctx);
static void ota_tx_progress(void *ctx, uint8_t node_id, uint8_t percent);
static void ota_progress_send(uint8_t state, uint8_t active_node,
                              uint8_t percent, uint8_t err,
                              const app_ota_job_t *job);
static const app_ota_tx_io_t ota_tx_io = {
  ota_tx_send,
  ota_tx_recv,
  ota_tx_flush_acks,
  ota_tx_abort_requested,
  ota_tx_log,
  ota_now_ms,
  NULL,
  ota_tx_target_confirmed,
  ota_tx_flush_tx,
  ota_tx_progress
};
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
  ota_job_queue = osMessageQueueNew(1U, sizeof(app_ota_job_t), NULL);
  ota_tx_queue = osMessageQueueNew(32U, sizeof(can_frame_t), NULL);
  ota_ack_queue = osMessageQueueNew(16U, sizeof(can_frame_t), NULL);
  {
    static const app_ota_rx_io_t rx_io = {
      ota_emit_line,
      ota_submit_job,
      NULL
    };
    app_ota_rx_init(&ota_rx_state, ota_image_buf, sizeof(ota_image_buf), &rx_io);
  }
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
  for (;;) {
    uint8_t byte;
    uint32_t now = HAL_GetTick();
    while (app_uart_read_byte(&byte) != 0) {
      app_ota_rx_feed_byte(&ota_rx_state, byte, now);
    }
    app_ota_rx_poll(&ota_rx_state, HAL_GetTick());
    osDelay(1U);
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
    uint8_t ack_node;

    /* 链路挂起：先同步清掉旧 OTA 发送队列与 CAN 邮箱，再允许 ota_sched 发 START 探测 */
    if (ota_flush_tx_request != 0U) {
      (void)osMessageQueueReset(ota_tx_queue);
      (void)bsp_can_abort_tx();
      ota_flush_tx_request = 0U;
    }

    /* ota_sched 提交的帧先入 bsp_can 队列，保持 bsp_can 只由本任务访问 */
    while (osMessageQueueGet(ota_tx_queue, &rx_frame, NULL, 0U) == osOK) {
      (void)bsp_can_send(rx_frame.id, rx_frame.data, rx_frame.dlc);
    }

    bsp_can_poll();

    while (bsp_can_recv(&rx_frame)) {
      if (ota_proto_is_ack_id(rx_frame.id, &ack_node) == 0) {
        /* 节点 A(0x712)/B(0x722) OTA ACK/状态帧交给 ota_sched，由发送端按活动节点过滤 */
        (void)osMessageQueuePut(ota_ack_queue, &rx_frame, 0U, 0U);
      } else {
        app_gateway_handle_frame(&rx_frame, now);
      }
    }

    stat = bsp_can_stat();
    bus_stat.rx_drop = stat->rx_drop;
    bus_stat.err_count = stat->err_count;
    bus_stat.lec = stat->lec;
    bus_stat.tec = stat->tec;
    bus_stat.rec = stat->rec;
    app_gateway_set_bus_stat(&bus_stat);

    app_gateway_poll(now);

    osDelay(1U);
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
  static const app_ota_sched_io_t sched_io = {
    ota_sched_preflight,
    ota_sched_tx_node,
    ota_sched_verify_node,
    ota_tx_log,
    NULL
  };
  (void)argument;
  for (;;) {
    app_ota_job_t job;
    if (osMessageQueueGet(ota_job_queue, &job, NULL, osWaitForever) == osOK) {
      int ret;

      ota_progress_job = &job;
      ota_progress_send((uint8_t)OTA_PROTO_PROGRESS_SENDING, 0U, 0U, 0U, &job);
      ret = app_ota_sched_run(&job, &sched_io);
      if (ret == APP_OTA_SCHED_OK) {
        uint8_t i;
        /* 节点 B 升级重启后可能错过单帧 DONE，重复广播几次供新应用刷新界面 */
        for (i = 0U; i < 3U; i++) {
          ota_progress_send((uint8_t)OTA_PROTO_PROGRESS_DONE, 0U, 100U, 0U,
                            &job);
          osDelay(100U);
        }
      } else {
        uint8_t err = (ret < 0) ? (uint8_t)(-ret) : (uint8_t)ret;
        ota_progress_send((uint8_t)OTA_PROTO_PROGRESS_ERROR, 0U, 0U, err,
                          &job);
      }
      ota_progress_job = NULL;
      app_ota_rx_tx_finished(&ota_rx_state);
    }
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

static void ota_emit_line(void *ctx, const char *line)
{
  (void)ctx;
  if (line != NULL) {
    /* 直接入日志队列，避免与 log_printf/vsnprintf 嵌套增加任务栈 */
    gateway_log_sink((const uint8_t *)line, (uint16_t)strlen(line));
  }
}

static int ota_submit_job(void *ctx, const app_ota_job_t *job)
{
  (void)ctx;
  if (ota_job_queue == NULL || job == NULL) {
    return -1;
  }
  return osMessageQueuePut(ota_job_queue, job, 0U, 0U) == osOK ? 0 : -1;
}

static int ota_tx_send(void *ctx, const can_frame_t *frame)
{
  (void)ctx;
  if (ota_tx_queue == NULL || frame == NULL) {
    return -1;
  }
  return osMessageQueuePut(ota_tx_queue, frame, 0U, 0U) == osOK ? 0 : -1;
}

static int ota_tx_recv(void *ctx, can_frame_t *frame, uint32_t timeout_ms)
{
  (void)ctx;
  if (ota_ack_queue == NULL || frame == NULL) {
    return -1;
  }
  if (osMessageQueueGet(ota_ack_queue, frame, NULL,
                        (uint32_t)pdMS_TO_TICKS(timeout_ms)) == osOK) {
    return 1;
  }
  return 0;
}

static void ota_tx_flush_acks(void *ctx)
{
  (void)ctx;
  if (ota_ack_queue != NULL) {
    (void)osMessageQueueReset(ota_ack_queue);
  }
}

static int ota_tx_abort_requested(void *ctx)
{
  (void)ctx;
  return app_ota_rx_abort_requested(&ota_rx_state);
}

static void ota_tx_log(void *ctx, const char *line)
{
  (void)ctx;
  if (line != NULL) {
    gateway_log_sink((const uint8_t *)line, (uint16_t)strlen(line));
  }
}

static void ota_progress_send(uint8_t state, uint8_t active_node,
                              uint8_t percent, uint8_t err,
                              const app_ota_job_t *job)
{
  ota_proto_progress_t progress;
  can_frame_t frame;

  if (job == NULL || ota_tx_queue == NULL) {
    return;
  }
  memset(&progress, 0, sizeof(progress));
  progress.state = state;
  progress.active_node = active_node;
  progress.percent = percent;
  progress.err = err;
  progress.ver_major = job->ver_major;
  progress.ver_minor = job->ver_minor;
  progress.ver_patch = job->ver_patch;
  progress.node_mask = job->node_mask;
  memset(&frame, 0, sizeof(frame));
  frame.id = OTA_PROTO_CAN_ID_PROGRESS;
  frame.dlc = OTA_PROTO_PROGRESS_DLC;
  if (ota_proto_encode_progress(&progress, frame.data) != 0) {
    return;
  }
  (void)ota_tx_send(NULL, &frame);
}

static void ota_tx_progress(void *ctx, uint8_t node_id, uint8_t percent)
{
  (void)ctx;
  if (ota_progress_job == NULL) {
    return;
  }
  ota_progress_send((uint8_t)OTA_PROTO_PROGRESS_SENDING, node_id, percent,
                    0U, ota_progress_job);
}

static uint32_t ota_now_ms(void *ctx)
{
  (void)ctx;
  return HAL_GetTick();
}

static int ota_sched_node_online(uint8_t node_id, uint32_t now)
{
  const app_gateway_node_t *node = app_gateway_node(node_id);

  if (node == NULL || node->online == 0U) {
    return 0;
  }
  return (now - node->last_rx_ms) <= APP_GATEWAY_HEARTBEAT_TIMEOUT_MS;
}

static int ota_sched_tx_node(void *ctx, const app_ota_job_t *job, uint8_t node_id)
{
  (void)ctx;
  ota_progress_send((uint8_t)OTA_PROTO_PROGRESS_SENDING, node_id, 0U, 0U,
                    job);
  return app_ota_tx_run_node(job, node_id, &ota_tx_io);
}

static int ota_tx_target_confirmed(void *ctx, uint8_t node_id,
                                   uint8_t ver_major, uint8_t ver_minor,
                                   uint8_t ver_patch)
{
  const app_gateway_node_t *node = app_gateway_node(node_id);
  (void)ctx;

  if (node == NULL || node->online == 0U ||
      node->state != (uint8_t)CAN_PROTO_STATE_APP) {
    return 0;
  }
  return node->fw_major == ver_major &&
         node->fw_minor == ver_minor &&
         node->fw_patch == ver_patch;
}

static void ota_tx_flush_tx(void *ctx)
{
  uint32_t start;
  (void)ctx;

  if (ota_tx_queue == NULL) {
    return;
  }
  ota_flush_tx_request = 1U;
  if (osKernelGetState() != osKernelRunning) {
    return;
  }
  start = HAL_GetTick();
  while (ota_flush_tx_request != 0U &&
         (uint32_t)(HAL_GetTick() - start) < 20U) {
    osDelay(1U);
  }
}

static int ota_sched_preflight(void *ctx, uint8_t node_mask, uint32_t timeout_ms)
{
  uint32_t start = HAL_GetTick();
  (void)ctx;

  for (;;) {
    uint32_t now = HAL_GetTick();
    int ok = 1;

    if ((node_mask & APP_OTA_NODE_MASK_A) != 0U &&
        ota_sched_node_online(APP_OTA_NODE_A_ID, now) == 0) {
      ok = 0;
    }
    if ((node_mask & APP_OTA_NODE_MASK_B) != 0U &&
        ota_sched_node_online(APP_OTA_NODE_B_ID, now) == 0) {
      ok = 0;
    }
    if (ok != 0) {
      return 0;
    }
    if ((now - start) >= timeout_ms) {
      return -1;
    }
    osDelay(50U);
  }
}

static int ota_sched_verify_node(void *ctx, uint8_t node_id,
                                 uint8_t ver_major, uint8_t ver_minor,
                                 uint8_t ver_patch, uint32_t timeout_ms)
{
  uint32_t start = HAL_GetTick();
  const app_gateway_node_t *node = app_gateway_node(node_id);
  uint32_t hb_before = (node != NULL) ? node->rx_count : 0U;
  (void)ctx;

  ota_progress_send((uint8_t)OTA_PROTO_PROGRESS_VERIFYING, node_id, 100U,
                    0U, ota_progress_job);
  for (;;) {
    uint32_t now = HAL_GetTick();

    node = app_gateway_node(node_id);
    if (node != NULL && node->online != 0U &&
        node->state == (uint8_t)CAN_PROTO_STATE_APP &&
        node->fw_major == ver_major &&
        node->fw_minor == ver_minor &&
        node->fw_patch == ver_patch &&
        node->rx_count != hb_before) {
      return 0;
    }
    if ((now - start) >= timeout_ms) {
      return -1;
    }
    osDelay(50U);
  }
}
/* USER CODE END Application */

