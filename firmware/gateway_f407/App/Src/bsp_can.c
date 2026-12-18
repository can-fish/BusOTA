#include "bsp_can.h"
#include "can.h"
#include "log.h"
#include "ringbuf.h"
#include <string.h>

#define CAN_QUEUE_FRAMES 32U
#define CAN_QUEUE_FRAME_BYTES (CAN_QUEUE_FRAMES * sizeof(can_frame_t))
#define CAN_QUEUE_STORAGE_BYTES 1024U
static uint8_t tx_storage[CAN_QUEUE_STORAGE_BYTES];
static uint8_t rx_storage[CAN_QUEUE_STORAGE_BYTES];
static ringbuf_t tx_queue, rx_queue;
static bsp_can_stat_t can_stat;
static uint32_t poll_count;

static int configure_filter(void)
{
    CAN_FilterTypeDef filter = {0};
    filter.FilterBank = 0U;
    filter.FilterMode = CAN_FILTERMODE_IDMASK;
    filter.FilterScale = CAN_FILTERSCALE_32BIT;
    filter.FilterFIFOAssignment = CAN_RX_FIFO0;
    filter.FilterActivation = ENABLE;
    filter.SlaveStartFilterBank = 14U;
    return HAL_CAN_ConfigFilter(&hcan1, &filter) == HAL_OK ? 0 : -1;
}

static int start_can(bsp_can_mode_t mode)
{
    uint32_t attempt;

    hcan1.Init.Mode = mode == BSP_CAN_LOOPBACK
                      ? CAN_MODE_SILENT_LOOPBACK
                      : CAN_MODE_NORMAL;
    hcan1.Init.Prescaler = 7U;
    hcan1.Init.SyncJumpWidth = CAN_SJW_1TQ;
    hcan1.Init.TimeSeg1 = CAN_BS1_9TQ;
    hcan1.Init.TimeSeg2 = CAN_BS2_2TQ;
    hcan1.Init.TimeTriggeredMode = DISABLE;
    hcan1.Init.AutoBusOff = ENABLE;
    hcan1.Init.AutoWakeUp = DISABLE;
    hcan1.Init.AutoRetransmission = ENABLE;
    hcan1.Init.ReceiveFifoLocked = DISABLE;
    hcan1.Init.TransmitFifoPriority = DISABLE;

    if (HAL_CAN_GetState(&hcan1) == HAL_CAN_STATE_LISTENING) {
        (void)HAL_CAN_Stop(&hcan1);
    }
    __HAL_DBGMCU_UNFREEZE_CAN1();

    for (attempt = 0U; attempt < 2U; attempt++) {
        /* 用 RCC 把 CAN1 外设硬复位一次：既保证 HAL_CAN_Init() 一定会重新调用
         * HAL_CAN_MspInit()（时钟 + GPIO + RX 上拉），也能把卡在初始化模式
         * （INAK 不清零）的控制器拉回来。 */
        __HAL_RCC_CAN1_FORCE_RESET();
        __HAL_RCC_CAN1_RELEASE_RESET();
        hcan1.State = HAL_CAN_STATE_RESET;
        hcan1.ErrorCode = HAL_CAN_ERROR_NONE;

        if (HAL_CAN_Init(&hcan1) != HAL_OK) {
            log_printf("[CAN] Init failed state=%lu err=0x%08lX MSR=0x%08lX APB1ENR=0x%08lX\r\n",
                       (unsigned long)hcan1.State,
                       (unsigned long)hcan1.ErrorCode,
                       (unsigned long)hcan1.Instance->MSR,
                       (unsigned long)RCC->APB1ENR);
            return -1;
        }

        if (configure_filter() != 0) {
            log_printf("[CAN] Filter failed state=%lu err=0x%08lX\r\n",
                       (unsigned long)hcan1.State,
                       (unsigned long)hcan1.ErrorCode);
            return -1;
        }

        /* WKUI 是粘滞标志（复位后控制器处于睡眠态时 RX 上的抖动就会置位）。
         * 它置位时硬件可能跳过“11 个连续隐性位”的空闲检测，导致 INAK 永不清零，
         * 所以退出初始化模式前先写 1 清掉。 */
        hcan1.Instance->MSR = CAN_MSR_WKUI;

        if (HAL_CAN_Start(&hcan1) == HAL_OK) {
            break;
        }

        log_printf("[CAN] Start failed attempt=%lu state=%lu err=0x%08lX MCR=0x%08lX MSR=0x%08lX BTR=0x%08lX APB1ENR=0x%08lX\r\n",
                   (unsigned long)(attempt + 1U),
                   (unsigned long)hcan1.State,
                   (unsigned long)hcan1.ErrorCode,
                   (unsigned long)hcan1.Instance->MCR,
                   (unsigned long)hcan1.Instance->MSR,
                   (unsigned long)hcan1.Instance->BTR,
                   (unsigned long)RCC->APB1ENR);
    }

    if (HAL_CAN_GetState(&hcan1) != HAL_CAN_STATE_LISTENING) {
        return -1;
    }

    if (HAL_CAN_ActivateNotification(&hcan1,
                                     CAN_IT_RX_FIFO0_MSG_PENDING) != HAL_OK) {
        log_printf("[CAN] Notify failed state=%lu err=0x%08lX\r\n",
                   (unsigned long)hcan1.State,
                   (unsigned long)hcan1.ErrorCode);
        return -1;
    }

    return 0;
}

int bsp_can_init(bsp_can_mode_t mode)
{
    if (HAL_CAN_GetState(&hcan1) == HAL_CAN_STATE_RESET) {
        log_printf("[CAN] handle is reset; call MX_CAN1_Init first\r\n");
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
    if (HAL_CAN_Stop(&hcan1) != HAL_OK) return -1;
    rb_reset(&tx_queue);
    rb_reset(&rx_queue);
    return start_can(mode);
}

int bsp_can_send(uint32_t id, const uint8_t *data, uint8_t dlc)
{
    can_frame_t frame;
    if (id > 0x7FFU || data == NULL || dlc > 8U) return -1;
    if (rb_used(&tx_queue) + sizeof(frame) > CAN_QUEUE_FRAME_BYTES) {
        can_stat.tx_overflow++;
        return -1;
    }
    frame.id = id;
    frame.dlc = dlc;
    memset(frame.data, 0, sizeof(frame.data));
    memcpy(frame.data, data, dlc);
    if (rb_write(&tx_queue, &frame, sizeof(frame)) != sizeof(frame)) { can_stat.tx_overflow++; return -1; }
    {
        uint32_t queued = rb_used(&tx_queue) / sizeof(frame);
        if (queued > can_stat.tx_queue_max) can_stat.tx_queue_max = queued;
    }
    return 0;
}

int bsp_can_abort_tx(void)
{
    rb_reset(&tx_queue);
    if (HAL_CAN_GetState(&hcan1) != HAL_CAN_STATE_LISTENING) {
        return -1;
    }
    return HAL_CAN_AbortTxRequest(&hcan1, CAN_TX_MAILBOX0 | CAN_TX_MAILBOX1 |
                                           CAN_TX_MAILBOX2) == HAL_OK ? 0 : -1;
}

void bsp_can_poll(void)
{
    can_frame_t frame;
    CAN_TxHeaderTypeDef header;
    uint32_t mailbox;
    while (HAL_CAN_GetTxMailboxesFreeLevel(&hcan1) != 0U && rb_read(&tx_queue, &frame, sizeof(frame)) == sizeof(frame)) {
        header.StdId = frame.id;
        header.ExtId = 0U;
        header.IDE = CAN_ID_STD;
        header.RTR = CAN_RTR_DATA;
        header.DLC = frame.dlc;
        header.TransmitGlobalTime = DISABLE;
        if (HAL_CAN_AddTxMessage(&hcan1, &header, frame.data, &mailbox) != HAL_OK) { can_stat.err_count++; break; }
        can_stat.tx_ok++;
    }
    if (++poll_count >= 100U) {
        uint32_t esr = hcan1.Instance->ESR;
        if (HAL_CAN_GetError(&hcan1) != HAL_CAN_ERROR_NONE) can_stat.err_count++;
        can_stat.lec = (uint8_t)((esr >> 4) & 0x07U);
        can_stat.tec = (uint8_t)((esr >> 16) & 0xFFU);
        can_stat.rec = (uint8_t)((esr >> 24) & 0xFFU);
        poll_count = 0U;
    }
}

int bsp_can_recv(can_frame_t *out)
{
    return out != NULL && rb_read(&rx_queue, out, sizeof(*out)) == sizeof(*out) ? 1 : 0;
}

const bsp_can_stat_t *bsp_can_stat(void) { return &can_stat; }

void HAL_CAN_RxFifo0MsgPendingCallback(CAN_HandleTypeDef *hcan)
{
    CAN_RxHeaderTypeDef header;
    can_frame_t frame;
    if (hcan != &hcan1) return;
    while (HAL_CAN_GetRxFifoFillLevel(hcan, CAN_RX_FIFO0) != 0U) {
        memset(&frame, 0, sizeof(frame));
        if (HAL_CAN_GetRxMessage(hcan, CAN_RX_FIFO0, &header, frame.data) != HAL_OK) break;
        frame.id = header.IDE == CAN_ID_STD ? header.StdId : header.ExtId;
        frame.dlc = header.DLC;
        if (rb_used(&rx_queue) + sizeof(frame) > CAN_QUEUE_FRAME_BYTES ||
            rb_write(&rx_queue, &frame, sizeof(frame)) != sizeof(frame)) {
            can_stat.rx_drop++;
        }
        else can_stat.rx_ok++;
    }
}
