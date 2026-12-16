#include "bsp_can.h"
#include "can.h"
#include "log.h"
#include "ringbuf.h"

#include <string.h>

#define CAN_QUEUE_FRAME_CAPACITY 32U
#define CAN_QUEUE_LIMIT_BYTES (CAN_QUEUE_FRAME_CAPACITY * sizeof(can_frame_t))
#define CAN_QUEUE_STORAGE_BYTES 1024U

static uint8_t tx_storage[CAN_QUEUE_STORAGE_BYTES];
static uint8_t rx_storage[CAN_QUEUE_STORAGE_BYTES];
static ringbuf_t tx_queue;
static ringbuf_t rx_queue;
static bsp_can_stat_t can_stat;
static uint32_t poll_count;

static int configure_filter(void)
{
    CAN_FilterTypeDef filter = {0};

    filter.FilterBank = 0U;
    filter.FilterMode = CAN_FILTERMODE_IDMASK;
    filter.FilterScale = CAN_FILTERSCALE_32BIT;
    filter.FilterIdHigh = 0U;
    filter.FilterIdLow = 0U;
    filter.FilterMaskIdHigh = 0U;
    filter.FilterMaskIdLow = 0U;
    filter.FilterFIFOAssignment = CAN_RX_FIFO0;
    filter.FilterActivation = ENABLE;

    return HAL_CAN_ConfigFilter(&hcan, &filter) == HAL_OK ? 0 : -1;
}

static int start_can(bsp_can_mode_t mode)
{
    hcan.Init.Mode = mode == BSP_CAN_LOOPBACK
                         ? CAN_MODE_SILENT_LOOPBACK
                         : CAN_MODE_NORMAL;
    hcan.Init.Prescaler = 9U;
    hcan.Init.SyncJumpWidth = CAN_SJW_1TQ;
    hcan.Init.TimeSeg1 = CAN_BS1_5TQ;
    hcan.Init.TimeSeg2 = CAN_BS2_2TQ;
    hcan.Init.TimeTriggeredMode = DISABLE;
    hcan.Init.AutoBusOff = ENABLE;
    hcan.Init.AutoWakeUp = DISABLE;
    hcan.Init.AutoRetransmission = ENABLE;
    hcan.Init.ReceiveFifoLocked = DISABLE;
    hcan.Init.TransmitFifoPriority = DISABLE;

    if (HAL_CAN_Init(&hcan) != HAL_OK) {
        log_printf("[CAN] init failed err=0x%08lX\r\n",
                   (unsigned long)HAL_CAN_GetError(&hcan));
        return -1;
    }
    if (configure_filter() != 0) {
        log_printf("[CAN] filter configuration failed\r\n");
        return -1;
    }
    if (HAL_CAN_Start(&hcan) != HAL_OK) {
        log_printf("[CAN] start failed err=0x%08lX MSR=0x%08lX\r\n",
                   (unsigned long)HAL_CAN_GetError(&hcan),
                   (unsigned long)hcan.Instance->MSR);
        return -1;
    }
    if (HAL_CAN_ActivateNotification(&hcan,
                                     CAN_IT_RX_FIFO0_MSG_PENDING) != HAL_OK) {
        log_printf("[CAN] RX notification failed err=0x%08lX\r\n",
                   (unsigned long)HAL_CAN_GetError(&hcan));
        return -1;
    }
    return 0;
}

int bsp_can_init(bsp_can_mode_t mode)
{
    if (HAL_RCC_GetPCLK1Freq() != 36000000U) {
        log_printf("[CAN] PCLK1=%lu (expect 36000000) BAUD-CFG-ERROR\r\n",
                   (unsigned long)HAL_RCC_GetPCLK1Freq());
        return -1;
    }
    if (HAL_CAN_GetState(&hcan) == HAL_CAN_STATE_RESET) {
        log_printf("[CAN] handle reset; MX_CAN_Init was not called\r\n");
        return -1;
    }

    memset(&can_stat, 0, sizeof(can_stat));
    rb_init(&tx_queue, tx_storage, sizeof(tx_storage));
    rb_init(&rx_queue, rx_storage, sizeof(rx_storage));
    poll_count = 0U;
    return start_can(mode);
}

int bsp_can_set_mode(bsp_can_mode_t mode)
{
    if (HAL_CAN_Stop(&hcan) != HAL_OK) {
        return -1;
    }
    rb_reset(&tx_queue);
    rb_reset(&rx_queue);
    return start_can(mode);
}

int bsp_can_send(uint32_t id, const uint8_t *data, uint8_t dlc)
{
    can_frame_t frame;
    uint16_t used;

    if (id > 0x7FFU || data == NULL || dlc > 8U) {
        return -1;
    }
    if ((uint32_t)rb_used(&tx_queue) + sizeof(frame) > CAN_QUEUE_LIMIT_BYTES) {
        can_stat.tx_overflow++;
        return -1;
    }

    frame.id = id;
    frame.dlc = dlc;
    memset(frame.data, 0, sizeof(frame.data));
    memcpy(frame.data, data, dlc);
    if (rb_write(&tx_queue, &frame, sizeof(frame)) != sizeof(frame)) {
        can_stat.tx_overflow++;
        return -1;
    }
    used = (uint16_t)(rb_used(&tx_queue) / sizeof(frame));
    if (used > can_stat.tx_queue_max) {
        can_stat.tx_queue_max = used;
    }
    return 0;
}

void bsp_can_poll(void)
{
    can_frame_t frame;
    CAN_TxHeaderTypeDef header;
    uint32_t mailbox;

    while (HAL_CAN_GetTxMailboxesFreeLevel(&hcan) != 0U &&
           rb_read(&tx_queue, &frame, sizeof(frame)) == sizeof(frame)) {
        header.StdId = frame.id;
        header.ExtId = 0U;
        header.IDE = CAN_ID_STD;
        header.RTR = CAN_RTR_DATA;
        header.DLC = frame.dlc;
        header.TransmitGlobalTime = DISABLE;
        if (HAL_CAN_AddTxMessage(&hcan, &header, frame.data, &mailbox) != HAL_OK) {
            tx_queue.tail = (uint16_t)((tx_queue.tail - sizeof(frame)) &
                                       (tx_queue.size - 1U));
            can_stat.err_count++;
            break;
        }
        can_stat.tx_ok++;
    }

    if (++poll_count >= 100U) {
        uint32_t esr = hcan.Instance->ESR;
        if (HAL_CAN_GetError(&hcan) != HAL_CAN_ERROR_NONE) {
            can_stat.err_count++;
        }
        can_stat.lec = (uint8_t)((esr >> 4) & 0x07U);
        can_stat.tec = (uint8_t)((esr >> 16) & 0xFFU);
        can_stat.rec = (uint8_t)((esr >> 24) & 0xFFU);
        poll_count = 0U;
    }
}

int bsp_can_recv(can_frame_t *out)
{
    return out != NULL && rb_read(&rx_queue, out, sizeof(*out)) == sizeof(*out)
               ? 1
               : 0;
}

const bsp_can_stat_t *bsp_can_stat(void)
{
    return &can_stat;
}

void HAL_CAN_RxFifo0MsgPendingCallback(CAN_HandleTypeDef *can_handle)
{
    CAN_RxHeaderTypeDef header;
    can_frame_t frame;

    if (can_handle != &hcan) {
        return;
    }
    while (HAL_CAN_GetRxFifoFillLevel(can_handle, CAN_RX_FIFO0) != 0U) {
        memset(&frame, 0, sizeof(frame));
        if (HAL_CAN_GetRxMessage(can_handle, CAN_RX_FIFO0, &header,
                                 frame.data) != HAL_OK) {
            break;
        }
        frame.id = header.IDE == CAN_ID_STD ? header.StdId : header.ExtId;
        frame.dlc = header.DLC;
        if ((uint32_t)rb_used(&rx_queue) + sizeof(frame) > CAN_QUEUE_LIMIT_BYTES ||
            rb_write(&rx_queue, &frame, sizeof(frame)) != sizeof(frame)) {
            can_stat.rx_drop++;
        } else {
            can_stat.rx_ok++;
        }
    }
}
