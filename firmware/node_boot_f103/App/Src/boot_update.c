#include "boot_update.h"

#include "boot_flash.h"
#include "crc16.h"
#include "flash_layout.h"
#include "ota_proto.h"

#include <stddef.h>

static uint8_t copy_page_buf[FLASH_LAYOUT_PAGE_SIZE];

static uint32_t get_le32(const uint8_t *buf)
{
  return (uint32_t)buf[0] |
         ((uint32_t)buf[1] << 8) |
         ((uint32_t)buf[2] << 16) |
         ((uint32_t)buf[3] << 24);
}

const char *boot_update_reason(int result)
{
  switch (result) {
  case BOOT_UPDATE_OK:
    return "ok";
  case BOOT_UPDATE_ERR_PARAM:
    return "invalid param";
  case BOOT_UPDATE_ERR_B_STATE:
    return "slot B state not valid";
  case BOOT_UPDATE_ERR_B_SIZE:
    return "slot B size invalid";
  case BOOT_UPDATE_ERR_B_CRC:
    return "slot B crc mismatch";
  case BOOT_UPDATE_ERR_B_VECTOR:
    return "slot B bad vector";
  case BOOT_UPDATE_ERR_ERASE:
    return "copy A erase failed";
  case BOOT_UPDATE_ERR_WRITE:
    return "copy A write failed";
  case BOOT_UPDATE_ERR_A_CRC:
    return "image A crc mismatch after copy";
  case BOOT_UPDATE_ERR_A_VECTOR:
    return "image A bad vector after copy";
  case BOOT_UPDATE_ERR_META:
    return "meta update failed";
  default:
    return "unknown error";
  }
}

static int check_slot_image(uint32_t start, uint32_t size, uint16_t crc16,
                            uint32_t max_size)
{
  uint8_t header[8];
  uint32_t msp;
  uint32_t reset_vec;
  uint32_t offset = 0U;
  uint16_t crc = CRC16_CCITT_INIT;

  if (size == 0U || size > max_size) {
    return OTA_PROTO_ERR_BAD_PARAM;
  }
  /* 通过 boot_flash_read 读取，主机 mock 与硬件 Flash 均可复用 */
  boot_flash_read(start, header, 8U);
  msp = get_le32(&header[0]);
  reset_vec = get_le32(&header[4]);
  if (msp < BOOT_RAM_START || msp > BOOT_RAM_END || (msp & 3U) != 0U) {
    return OTA_PROTO_ERR_VECTOR;
  }
  if (reset_vec < FLASH_APP_A_START || reset_vec >= FLASH_APP_A_END ||
      (reset_vec & 1U) == 0U) {
    return OTA_PROTO_ERR_VECTOR;
  }
  while (offset < size) {
    uint32_t chunk = size - offset;

    if (chunk > FLASH_LAYOUT_PAGE_SIZE) {
      chunk = FLASH_LAYOUT_PAGE_SIZE;
    }
    boot_flash_read(start + offset, copy_page_buf, chunk);
    crc = crc16_ccitt_update(crc, copy_page_buf, (uint16_t)chunk);
    offset += chunk;
  }
  if (crc != crc16) {
    return OTA_PROTO_ERR_CRC;
  }
  return OTA_PROTO_ERR_OK;
}

static int copy_b_to_a(const boot_meta_t *meta)
{
  uint32_t size = meta->slot_b_size;
  uint32_t offset = 0U;

  while (offset < size) {
    uint32_t chunk = size - offset;
    uint32_t write_len;
    int ret;

    if (chunk > FLASH_LAYOUT_PAGE_SIZE) {
      chunk = FLASH_LAYOUT_PAGE_SIZE;
    }
    boot_flash_read(FLASH_APP_B_START + offset, copy_page_buf, chunk);
    write_len = chunk;
    if ((write_len & 1U) != 0U) {
      copy_page_buf[write_len] = 0xFFU;
      write_len++;
    }

    ret = boot_flash_erase_page(FLASH_APP_A_START + offset);
    if (ret != BOOT_FLASH_OK) {
      return BOOT_UPDATE_ERR_ERASE;
    }
    ret = boot_flash_write(FLASH_APP_A_START + offset, copy_page_buf, write_len);
    if (ret != BOOT_FLASH_OK) {
      return BOOT_UPDATE_ERR_WRITE;
    }
    offset += chunk;
  }
  return BOOT_UPDATE_OK;
}

int boot_update_install_b(const boot_meta_t *meta)
{
  int check;
  int ret;
  boot_meta_t next;

  if (meta == NULL) {
    return BOOT_UPDATE_ERR_PARAM;
  }
  if (meta->slot_b_state != BOOT_SLOT_STATE_VALID) {
    return BOOT_UPDATE_ERR_B_STATE;
  }
  if (meta->slot_b_size == 0U || meta->slot_b_size > FLASH_APP_B_SIZE) {
    return BOOT_UPDATE_ERR_B_SIZE;
  }

  check = check_slot_image(FLASH_APP_B_START, meta->slot_b_size,
                           meta->slot_b_crc16, FLASH_APP_B_SIZE);
  if (check == OTA_PROTO_ERR_CRC) {
    return BOOT_UPDATE_ERR_B_CRC;
  }
  if (check == OTA_PROTO_ERR_VECTOR) {
    return BOOT_UPDATE_ERR_B_VECTOR;
  }
  if (check != OTA_PROTO_ERR_OK) {
    return BOOT_UPDATE_ERR_B_SIZE;
  }

  ret = copy_b_to_a(meta);
  if (ret != BOOT_UPDATE_OK) {
    return ret;
  }

  check = check_slot_image(FLASH_APP_A_START, meta->slot_b_size,
                           meta->slot_b_crc16, FLASH_APP_A_SIZE);
  if (check == OTA_PROTO_ERR_VECTOR) {
    return BOOT_UPDATE_ERR_A_VECTOR;
  }
  if (check != OTA_PROTO_ERR_OK) {
    return BOOT_UPDATE_ERR_A_CRC;
  }

  next = *meta;
  next.boot_target = BOOT_TARGET_A;
  next.slot_a_state = BOOT_SLOT_STATE_VALID;
  next.slot_a_size = meta->slot_b_size;
  next.slot_a_crc16 = meta->slot_b_crc16;
  next.slot_a_ver_major = meta->slot_b_ver_major;
  next.slot_a_ver_minor = meta->slot_b_ver_minor;
  next.slot_a_ver_patch = meta->slot_b_ver_patch;
  next.slot_b_state = BOOT_SLOT_STATE_EMPTY;
  next.slot_b_size = 0U;
  next.slot_b_crc16 = 0U;
  next.slot_b_ver_major = 0U;
  next.slot_b_ver_minor = 0U;
  next.slot_b_ver_patch = 0U;
  next.copy_progress = 0U;

  if (boot_meta_save(&next) != BOOT_META_OK) {
    return BOOT_UPDATE_ERR_META;
  }
  return BOOT_UPDATE_OK;
}
