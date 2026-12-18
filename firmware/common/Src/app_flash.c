#include "app_flash.h"

#include "boot_flash.h"
#include "boot_meta.h"
#include "flash_layout.h"

#include <stddef.h>

#define APP_FLASH_B_PAGES (FLASH_APP_B_SIZE / FLASH_LAYOUT_PAGE_SIZE)

static uint32_t erased_pages_mask;

int app_flash_begin_update(void)
{
  erased_pages_mask = 0U;
  return BOOT_FLASH_OK;
}

int app_flash_write_b(uint32_t offset, const uint8_t *data, uint8_t len)
{
  uint32_t i = 0U;

  if (data == NULL || len == 0U || (offset & 1U) != 0U ||
      offset >= FLASH_APP_B_SIZE ||
      (uint32_t)len > (FLASH_APP_B_SIZE - offset)) {
    return BOOT_FLASH_ERR_PARAM;
  }

  while (i < (uint32_t)len) {
    uint32_t addr = FLASH_APP_B_START + offset + i;
    uint32_t page_idx = (addr - FLASH_APP_B_START) / FLASH_LAYOUT_PAGE_SIZE;
    uint32_t page_addr = FLASH_APP_B_START + page_idx * FLASH_LAYOUT_PAGE_SIZE;
    uint32_t page_bit = 1UL << page_idx;
    uint8_t half[2];
    uint8_t current[2];
    uint32_t step;
    int ret;

    if (page_idx >= APP_FLASH_B_PAGES) {
      return BOOT_FLASH_ERR_PARAM;
    }
    if ((erased_pages_mask & page_bit) == 0U) {
      ret = boot_flash_erase_page(page_addr);
      if (ret != BOOT_FLASH_OK) {
        return ret;
      }
      erased_pages_mask |= page_bit;
    }

    half[0] = data[i];
    if ((i + 1U) < (uint32_t)len) {
      half[1] = data[i + 1U];
      step = 2U;
    } else {
      half[1] = 0xFFU;
      step = 1U;
    }

    /* 重试同一帧时跳过已经写对的半字；若目标半字已写过且内容不同则报错 */
    boot_flash_read(addr, current, 2U);
    if (current[0] == half[0] && current[1] == half[1]) {
      i += step;
      continue;
    }
    if (current[0] != 0xFFU || current[1] != 0xFFU) {
      return BOOT_FLASH_ERR_VERIFY;
    }

    ret = boot_flash_write(addr, half, 2U);
    if (ret != BOOT_FLASH_OK) {
      return ret;
    }
    i += step;
  }
  return BOOT_FLASH_OK;
}

int app_flash_read_b(uint32_t offset, uint8_t *out, uint32_t len)
{
  if (out == NULL || len == 0U || offset >= FLASH_APP_B_SIZE ||
      len > (FLASH_APP_B_SIZE - offset)) {
    return BOOT_FLASH_ERR_PARAM;
  }
  boot_flash_read(FLASH_APP_B_START + offset, out, len);
  return BOOT_FLASH_OK;
}

int app_flash_save_meta_b(uint32_t size, uint16_t crc16,
                          uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch)
{
  boot_meta_t meta;
  int ret;

  ret = boot_meta_load(&meta, NULL);
  if (ret != BOOT_META_OK) {
    return ret;
  }
  meta.boot_target = BOOT_TARGET_B;
  meta.slot_b_state = BOOT_SLOT_STATE_TRIAL;
  meta.slot_b_size = size;
  meta.slot_b_crc16 = crc16;
  meta.slot_b_ver_major = ver_major;
  meta.slot_b_ver_minor = ver_minor;
  meta.slot_b_ver_patch = ver_patch;
  meta.trial_boots = 0U;
  meta.swap_stage = BOOT_SWAP_STAGE_IDLE;
  meta.swap_dir = BOOT_SWAP_DIR_NONE;
  meta.copy_progress = 0U;
  return boot_meta_save(&meta);
}

int app_flash_confirm_a(uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch)
{
  boot_meta_t meta;
  int ret;

  ret = boot_meta_load(&meta, NULL);
  if (ret != BOOT_META_OK) {
    return ret;
  }
  if (meta.boot_target != BOOT_TARGET_A) {
    return BOOT_META_ERR_TARGET;
  }
  if (meta.slot_a_state == BOOT_SLOT_STATE_VALID) {
    return BOOT_META_OK;
  }
  if (meta.slot_a_state != BOOT_SLOT_STATE_TRIAL) {
    return BOOT_META_ERR_STATE;
  }
  if (meta.slot_a_ver_major != ver_major ||
      meta.slot_a_ver_minor != ver_minor ||
      meta.slot_a_ver_patch != ver_patch) {
    return BOOT_META_ERR_VERSION;
  }
  meta.slot_a_state = BOOT_SLOT_STATE_VALID;
  meta.trial_boots = 0U;
  meta.swap_stage = BOOT_SWAP_STAGE_IDLE;
  meta.swap_dir = BOOT_SWAP_DIR_NONE;
  meta.copy_progress = 0U;
  meta.slot_b_state = BOOT_SLOT_STATE_EMPTY;
  meta.slot_b_size = 0U;
  meta.slot_b_crc16 = 0U;
  meta.slot_b_ver_major = 0U;
  meta.slot_b_ver_minor = 0U;
  meta.slot_b_ver_patch = 0U;
  return boot_meta_save(&meta);
}
