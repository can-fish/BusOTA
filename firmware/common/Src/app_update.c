#include "app_update.h"

#include "ota_proto.h"

#include <stddef.h>

static app_update_port_t port;
static uint8_t port_ready;
static uint32_t ctrl_id;
static uint32_t data_id;
static uint32_t ack_id;

static app_update_state_t state;
static uint32_t image_size;
static uint16_t image_crc;
static uint8_t image_ver_major;
static uint8_t image_ver_minor;
static uint8_t image_ver_patch;
static uint16_t expected_seq;
static uint16_t total_frames;
static uint16_t last_acked;
static uint32_t last_rx_ms;
static uint32_t reset_at_ms;
static uint8_t reset_pending;

static void send_ack(uint8_t type, uint8_t err, uint16_t seq)
{
  ota_proto_ack_t ack;
  uint8_t data[OTA_PROTO_FRAME_DLC];

  if (port_ready == 0U || port.send == NULL) {
    return;
  }
  ack.type = type;
  ack.err = err;
  ack.seq = seq;
  if (ota_proto_encode_ack(&ack, data) == 0) {
    (void)port.send(ack_id, data, OTA_PROTO_FRAME_DLC);
  }
}

void app_update_init(const app_update_port_t *new_port, uint8_t node_id, uint32_t now_ms)
{
  port_ready = 0U;
  state = APP_UPDATE_IDLE;
  reset_pending = 0U;
  expected_seq = 0U;
  total_frames = 0U;
  last_acked = 0U;
  last_rx_ms = now_ms;

  if (new_port == NULL) {
    return;
  }
  port = *new_port;
  if (port.flash_begin == NULL || port.flash_write == NULL ||
      port.flash_check == NULL || port.meta_save == NULL ||
      port.send == NULL || port.reset == NULL) {
    return;
  }
  if (ota_proto_can_id(node_id, OTA_PROTO_CAN_TYPE_CTRL, &ctrl_id) != 0 ||
      ota_proto_can_id(node_id, OTA_PROTO_CAN_TYPE_DATA, &data_id) != 0 ||
      ota_proto_can_id(node_id, OTA_PROTO_CAN_TYPE_ACK, &ack_id) != 0) {
    return;
  }
  port_ready = 1U;
}

static uint8_t session_matches(const ota_proto_ctrl_t *ctrl)
{
  return ctrl->size == image_size &&
         ctrl->crc16 == image_crc &&
         ctrl->ver_major == image_ver_major &&
         ctrl->ver_minor == image_ver_minor &&
         ctrl->ver_patch == image_ver_patch;
}

static void handle_start(const ota_proto_ctrl_t *ctrl, uint32_t now_ms)
{
  uint16_t frames;

  if (state == APP_UPDATE_RECEIVING || state == APP_UPDATE_PAUSED) {
    if (session_matches(ctrl) != 0U) {
      /* 断链重连：同参数 START 幂等恢复，不擦除/不重置已写前缀；ACK.seq=next_seq */
      state = APP_UPDATE_RECEIVING;
      last_rx_ms = now_ms;
      send_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, expected_seq);
    } else {
      send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BUSY, 0U);
    }
    return;
  }
  if (state != APP_UPDATE_IDLE) {
    send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BUSY, 0U);
    return;
  }
  frames = ota_proto_frame_count(ctrl->size);
  if (frames == 0U) {
    send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BAD_PARAM, 0U);
    return;
  }
  if (port.flash_begin() != 0) {
    send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_FLASH, 0U);
    return;
  }

  image_size = ctrl->size;
  image_crc = ctrl->crc16;
  image_ver_major = ctrl->ver_major;
  image_ver_minor = ctrl->ver_minor;
  image_ver_patch = ctrl->ver_patch;
  total_frames = frames;
  expected_seq = 0U;
  last_acked = 0U;
  last_rx_ms = now_ms;
  reset_pending = 0U;
  state = APP_UPDATE_RECEIVING;
  send_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
}

static void handle_data(const ota_proto_data_t *data, uint32_t now_ms)
{
  uint8_t frame_len;
  uint32_t offset;

  if (state == APP_UPDATE_PAUSED) {
    /* 挂起后旧窗口/残留 DATA 一律忽略，等待网关 START 探测后再恢复 */
    return;
  }
  if (state != APP_UPDATE_RECEIVING) {
    send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_IDLE, 0U);
    return;
  }
  last_rx_ms = now_ms;

  if (data->seq < expected_seq) {
    /* 重复帧：幂等 ACK 最后按序序号，不重复写 Flash */
    send_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, last_acked);
    return;
  }
  if (data->seq > expected_seq) {
    send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_SEQ, expected_seq);
    return;
  }
  if (data->seq >= total_frames) {
    send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_SEQ, expected_seq);
    return;
  }

  frame_len = ota_proto_frame_size(image_size, data->seq);
  offset = ota_proto_frame_offset(data->seq);
  if (frame_len == 0U) {
    send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_SEQ, expected_seq);
    return;
  }
  if (port.flash_write(offset, data->data, frame_len) != 0) {
    send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_FLASH, expected_seq);
    return;
  }

  last_acked = data->seq;
  expected_seq++;
  send_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, data->seq);
}

static void handle_end(uint32_t now_ms)
{
  int check_err;
  int meta_ret;

  if (state != APP_UPDATE_RECEIVING) {
    send_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_IDLE, 0U);
    return;
  }
  if (expected_seq != total_frames) {
    state = APP_UPDATE_IDLE;
    reset_pending = 0U;
    send_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_SEQ, 0U);
    return;
  }

  check_err = port.flash_check(image_size, image_crc);
  if (check_err != (int)OTA_PROTO_ERR_OK) {
    if (check_err != (int)OTA_PROTO_ERR_BAD_PARAM &&
        check_err != (int)OTA_PROTO_ERR_CRC &&
        check_err != (int)OTA_PROTO_ERR_VECTOR) {
      check_err = (int)OTA_PROTO_ERR_CRC;
    }
    state = APP_UPDATE_IDLE;
    reset_pending = 0U;
    send_ack(OTA_PROTO_ACK_DONE, (uint8_t)check_err, 0U);
    return;
  }

  meta_ret = port.meta_save(image_size, image_crc,
                            image_ver_major, image_ver_minor, image_ver_patch);
  if (meta_ret != 0) {
    state = APP_UPDATE_IDLE;
    reset_pending = 0U;
    send_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_META, 0U);
    return;
  }

  state = APP_UPDATE_READY;
  reset_pending = 1U;
  reset_at_ms = now_ms + APP_UPDATE_RESET_DELAY_MS;
  send_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_OK, 0U);
}

void app_update_handle_frame(const can_frame_t *frame, uint32_t now_ms)
{
  if (port_ready == 0U || frame == NULL) {
    return;
  }

  if (frame->id == ctrl_id) {
    ota_proto_ctrl_t ctrl;

    if (ota_proto_decode_ctrl(frame->data, frame->dlc, &ctrl) != 0) {
      send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BAD_PARAM, 0U);
      return;
    }
    if (ctrl.cmd == OTA_PROTO_CMD_START) {
      handle_start(&ctrl, now_ms);
    } else if (ctrl.cmd == OTA_PROTO_CMD_END) {
      handle_end(now_ms);
    } else {
      state = APP_UPDATE_IDLE;
      reset_pending = 0U;
      send_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    }
    return;
  }

  if (frame->id == data_id) {
    ota_proto_data_t data;

    if (ota_proto_decode_data(frame->data, frame->dlc, &data) != 0) {
      if (state == APP_UPDATE_PAUSED) {
        return;
      }
      send_ack(OTA_PROTO_ACK_NACK, (uint8_t)OTA_PROTO_ERR_BAD_PARAM,
               state == APP_UPDATE_RECEIVING ? expected_seq : 0U);
      return;
    }
    handle_data(&data, now_ms);
  }
}

void app_update_poll(uint32_t now_ms)
{
  if (port_ready == 0U) {
    return;
  }

  if (state == APP_UPDATE_RECEIVING &&
      (int32_t)(now_ms - last_rx_ms) >= (int32_t)APP_UPDATE_RX_TIMEOUT_MS) {
    /* 链路中断不丢会话：进入 PAUSED，保留 expected_seq 与 Flash 页位图 */
    state = APP_UPDATE_PAUSED;
    reset_pending = 0U;
    return;
  }

  if (state == APP_UPDATE_READY && reset_pending != 0U &&
      (int32_t)(now_ms - reset_at_ms) >= 0) {
    reset_pending = 0U;
    port.reset();
  }
}

app_update_state_t app_update_state(void)
{
  return state;
}

int app_update_is_busy(void)
{
  return state != APP_UPDATE_IDLE;
}
