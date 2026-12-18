#ifndef BUSOTA_APP_UPDATE_H
#define BUSOTA_APP_UPDATE_H

#include <stdint.h>

#include "can_frame.h"

#define APP_UPDATE_RX_TIMEOUT_MS 2000U
#define APP_UPDATE_RESET_DELAY_MS 100U

typedef enum {
  APP_UPDATE_IDLE = 0,
  APP_UPDATE_RECEIVING = 1,
  APP_UPDATE_READY = 2,
  APP_UPDATE_PAUSED = 3 /* 链路超时挂起：保留会话与 B 区前缀，等待同参数 START 续传 */
} app_update_state_t;

/* 节点侧 OTA 端口：由具体工程注入 Flash/元数据/发送/复位实现，便于主机 mock 单测 */
typedef struct {
  int (*flash_begin)(void);
  int (*flash_write)(uint32_t offset, const uint8_t *data, uint8_t len);
  int (*flash_check)(uint32_t size, uint16_t crc16);
  int (*meta_save)(uint32_t size, uint16_t crc16,
                   uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch);
  int (*send)(uint32_t id, const uint8_t *data, uint8_t dlc);
  void (*reset)(void);
} app_update_port_t;

void app_update_init(const app_update_port_t *port, uint8_t node_id, uint32_t now_ms);
void app_update_handle_frame(const can_frame_t *frame, uint32_t now_ms);
void app_update_poll(uint32_t now_ms);

app_update_state_t app_update_state(void);
int app_update_is_busy(void);

#endif /* BUSOTA_APP_UPDATE_H */
