#include "boot_update.h"

#include "boot_flash.h"
#include "crc16.h"
#include "flash_layout.h"
#include "ota_proto.h"

#include <stddef.h>

#ifndef BUSOTA_TEST_HOLD_STAGE
#define BUSOTA_TEST_HOLD_STAGE 0U
#define BUSOTA_TEST_HOLD_PAGE 0U
#endif

#if BUSOTA_TEST_HOLD_STAGE != 0
#include "main.h"
#include "boot_log.h"
#endif

/* W6 硬件掉电测试用 hold 窗口：生产构建宏为 0，不生成任何代码 */
static void swap_test_hold(uint8_t stage, uint32_t page)
{
#if BUSOTA_TEST_HOLD_STAGE != 0
  if (stage == (uint8_t)BUSOTA_TEST_HOLD_STAGE &&
      page == (uint32_t)BUSOTA_TEST_HOLD_PAGE) {
    boot_log_printf("[BOOT] TEST_HOLD stage=%u page=%lu\r\n",
                    (unsigned int)stage, (unsigned long)page);
    HAL_Delay(10000U);
  }
#else
  (void)stage;
  (void)page;
#endif
}

/* 单页缓冲：CRC 校验、首次安装拷贝、A/B swap 共用，控制 Bootloader RAM 增量 */
static uint8_t page_buf[FLASH_LAYOUT_PAGE_SIZE];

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
    return "flash erase failed";
  case BOOT_UPDATE_ERR_WRITE:
    return "flash write failed";
  case BOOT_UPDATE_ERR_A_CRC:
    return "image A crc mismatch";
  case BOOT_UPDATE_ERR_A_VECTOR:
    return "image A bad vector";
  case BOOT_UPDATE_ERR_META:
    return "meta update failed";
  case BOOT_UPDATE_ERR_NO_BACKUP:
    return "no valid rollback backup";
  case BOOT_UPDATE_ERR_TRIAL:
    return "slot A not trial";
  default:
    return "unknown error";
  }
}

static int b_state_installable(uint8_t state)
{
  return state == BOOT_SLOT_STATE_VALID ||
         state == BOOT_SLOT_STATE_TRIAL;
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
    boot_flash_read(start + offset, page_buf, chunk);
    crc = crc16_ccitt_update(crc, page_buf, (uint16_t)chunk);
    offset += chunk;
  }
  if (crc != crc16) {
    return OTA_PROTO_ERR_CRC;
  }
  return OTA_PROTO_ERR_OK;
}

static int old_a_valid(const boot_meta_t *meta)
{
  if (meta->slot_a_state != BOOT_SLOT_STATE_VALID) {
    return 0;
  }
  return check_slot_image(FLASH_APP_A_START, meta->slot_a_size,
                          meta->slot_a_crc16, FLASH_APP_A_SIZE) ==
         OTA_PROTO_ERR_OK;
}

static void swap_slot_descriptors(boot_meta_t *meta)
{
  uint32_t a_size = meta->slot_a_size;
  uint16_t a_crc = meta->slot_a_crc16;
  uint8_t a_major = meta->slot_a_ver_major;
  uint8_t a_minor = meta->slot_a_ver_minor;
  uint8_t a_patch = meta->slot_a_ver_patch;

  meta->slot_a_size = meta->slot_b_size;
  meta->slot_a_crc16 = meta->slot_b_crc16;
  meta->slot_a_ver_major = meta->slot_b_ver_major;
  meta->slot_a_ver_minor = meta->slot_b_ver_minor;
  meta->slot_a_ver_patch = meta->slot_b_ver_patch;

  meta->slot_b_size = a_size;
  meta->slot_b_crc16 = a_crc;
  meta->slot_b_ver_major = a_major;
  meta->slot_b_ver_minor = a_minor;
  meta->slot_b_ver_patch = a_patch;
}

static int finalize_install_swap(boot_meta_t *meta)
{
  boot_meta_t next = *meta;

  swap_slot_descriptors(&next);
  next.boot_target = BOOT_TARGET_A;
  next.slot_a_state = BOOT_SLOT_STATE_TRIAL;
  next.slot_b_state = BOOT_SLOT_STATE_VALID;
  next.trial_boots = 0U;
  next.swap_stage = BOOT_SWAP_STAGE_IDLE;
  next.swap_dir = BOOT_SWAP_DIR_NONE;
  next.copy_progress = 0U;

  if (boot_meta_save(&next) != BOOT_META_OK) {
    return BOOT_UPDATE_ERR_META;
  }
  *meta = next;
  return BOOT_UPDATE_OK;
}

static int finalize_rollback_swap(boot_meta_t *meta)
{
  boot_meta_t next = *meta;

  swap_slot_descriptors(&next);
  next.boot_target = BOOT_TARGET_A;
  next.slot_a_state = BOOT_SLOT_STATE_VALID;
  next.slot_b_state = BOOT_SLOT_STATE_EMPTY;
  next.slot_b_size = 0U;
  next.slot_b_crc16 = 0U;
  next.slot_b_ver_major = 0U;
  next.slot_b_ver_minor = 0U;
  next.slot_b_ver_patch = 0U;
  next.trial_boots = 0U;
  next.swap_stage = BOOT_SWAP_STAGE_IDLE;
  next.swap_dir = BOOT_SWAP_DIR_NONE;
  next.copy_progress = 0U;

  if (boot_meta_save(&next) != BOOT_META_OK) {
    return BOOT_UPDATE_ERR_META;
  }
  *meta = next;
  return BOOT_UPDATE_OK;
}

/* A/B 整区 swap：使用 Param 最后一页作 scratch，按页记录 3 个阶段到元数据日志。
 * 任意时刻掉电后重启，boot_update_resume_swap() 可从最近有效元数据副本重做当前阶段。 */
static int swap_run(boot_meta_t *meta)
{
  uint32_t start_progress;

  if (meta->swap_stage > BOOT_SWAP_STAGE_SCRATCH_TO_B ||
      meta->copy_progress > BOOT_SWAP_PAGES) {
    return BOOT_UPDATE_ERR_PARAM;
  }
  start_progress = meta->copy_progress;

  while (meta->copy_progress < BOOT_SWAP_PAGES) {
    uint32_t page = meta->copy_progress;
    uint32_t offset = page * FLASH_LAYOUT_PAGE_SIZE;

    if (meta->swap_stage == BOOT_SWAP_STAGE_IDLE) {
      meta->swap_stage = BOOT_SWAP_STAGE_A_TO_SCRATCH;
      if (boot_meta_save(meta) != BOOT_META_OK) {
        return BOOT_UPDATE_ERR_META;
      }
    }

    if (meta->swap_stage == BOOT_SWAP_STAGE_A_TO_SCRATCH) {
      swap_test_hold(BOOT_SWAP_STAGE_A_TO_SCRATCH, page);
      boot_flash_read(FLASH_APP_A_START + offset, page_buf,
                      FLASH_LAYOUT_PAGE_SIZE);
      if (boot_flash_erase_page(FLASH_SWAP_SCRATCH_ADDR) != BOOT_FLASH_OK) {
        return BOOT_UPDATE_ERR_ERASE;
      }
      if (boot_flash_write(FLASH_SWAP_SCRATCH_ADDR, page_buf,
                           FLASH_LAYOUT_PAGE_SIZE) != BOOT_FLASH_OK) {
        return BOOT_UPDATE_ERR_WRITE;
      }
      meta->swap_stage = BOOT_SWAP_STAGE_B_TO_A;
      if (boot_meta_save(meta) != BOOT_META_OK) {
        return BOOT_UPDATE_ERR_META;
      }
    }

    if (meta->swap_stage == BOOT_SWAP_STAGE_B_TO_A) {
      swap_test_hold(BOOT_SWAP_STAGE_B_TO_A, page);
      boot_flash_read(FLASH_APP_B_START + offset, page_buf,
                      FLASH_LAYOUT_PAGE_SIZE);
      if (boot_flash_erase_page(FLASH_APP_A_START + offset) != BOOT_FLASH_OK) {
        return BOOT_UPDATE_ERR_ERASE;
      }
      if (boot_flash_write(FLASH_APP_A_START + offset, page_buf,
                           FLASH_LAYOUT_PAGE_SIZE) != BOOT_FLASH_OK) {
        return BOOT_UPDATE_ERR_WRITE;
      }
      meta->swap_stage = BOOT_SWAP_STAGE_SCRATCH_TO_B;
      if (boot_meta_save(meta) != BOOT_META_OK) {
        return BOOT_UPDATE_ERR_META;
      }
    }

    if (meta->swap_stage == BOOT_SWAP_STAGE_SCRATCH_TO_B) {
      swap_test_hold(BOOT_SWAP_STAGE_SCRATCH_TO_B, page);
      boot_flash_read(FLASH_SWAP_SCRATCH_ADDR, page_buf,
                      FLASH_LAYOUT_PAGE_SIZE);
      if (boot_flash_erase_page(FLASH_APP_B_START + offset) != BOOT_FLASH_OK) {
        return BOOT_UPDATE_ERR_ERASE;
      }
      if (boot_flash_write(FLASH_APP_B_START + offset, page_buf,
                           FLASH_LAYOUT_PAGE_SIZE) != BOOT_FLASH_OK) {
        return BOOT_UPDATE_ERR_WRITE;
      }
      meta->copy_progress = page + 1U;
      meta->swap_stage = (meta->copy_progress < BOOT_SWAP_PAGES)
                             ? BOOT_SWAP_STAGE_A_TO_SCRATCH
                             : BOOT_SWAP_STAGE_IDLE;
      if (boot_meta_save(meta) != BOOT_META_OK) {
        return BOOT_UPDATE_ERR_META;
      }
    }
  }
  /* stage 4：交换页已完成，元数据最终提交前 hold 窗口 */
  if (meta->copy_progress == BOOT_SWAP_PAGES &&
      start_progress < BOOT_SWAP_PAGES) {
    swap_test_hold(4U, 0U);
  }
  return BOOT_UPDATE_OK;
}

int boot_update_resume_swap(boot_meta_t *meta)
{
  int ret;

  if (meta == NULL) {
    return BOOT_UPDATE_ERR_PARAM;
  }
  if (meta->swap_dir == BOOT_SWAP_DIR_NONE) {
    return BOOT_UPDATE_OK;
  }
  if (meta->swap_dir != BOOT_SWAP_DIR_INSTALL &&
      meta->swap_dir != BOOT_SWAP_DIR_ROLLBACK) {
    return BOOT_UPDATE_ERR_PARAM;
  }

  ret = swap_run(meta);
  if (ret != BOOT_UPDATE_OK) {
    return ret;
  }
  if (meta->swap_dir == BOOT_SWAP_DIR_INSTALL) {
    return finalize_install_swap(meta);
  }
  return finalize_rollback_swap(meta);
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
    boot_flash_read(FLASH_APP_B_START + offset, page_buf, chunk);
    write_len = chunk;
    if ((write_len & 1U) != 0U) {
      page_buf[write_len] = 0xFFU;
      write_len++;
    }

    ret = boot_flash_erase_page(FLASH_APP_A_START + offset);
    if (ret != BOOT_FLASH_OK) {
      return BOOT_UPDATE_ERR_ERASE;
    }
    ret = boot_flash_write(FLASH_APP_A_START + offset, page_buf, write_len);
    if (ret != BOOT_FLASH_OK) {
      return BOOT_UPDATE_ERR_WRITE;
    }
    offset += chunk;
  }
  return BOOT_UPDATE_OK;
}

int boot_update_install_b(boot_meta_t *meta)
{
  int check;
  int ret;

  if (meta == NULL) {
    return BOOT_UPDATE_ERR_PARAM;
  }
  if (meta->swap_dir == BOOT_SWAP_DIR_INSTALL) {
    return boot_update_resume_swap(meta);
  }
  if (meta->swap_dir != BOOT_SWAP_DIR_NONE) {
    return BOOT_UPDATE_ERR_PARAM;
  }
  if (meta->boot_target != BOOT_TARGET_B) {
    return BOOT_UPDATE_ERR_B_STATE;
  }
  if (!b_state_installable(meta->slot_b_state)) {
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

  if (old_a_valid(meta)) {
    boot_meta_t journal = *meta;

    journal.trial_boots = 0U;
    journal.swap_stage = BOOT_SWAP_STAGE_A_TO_SCRATCH;
    journal.swap_dir = BOOT_SWAP_DIR_INSTALL;
    journal.copy_progress = 0U;
    if (boot_meta_save(&journal) != BOOT_META_OK) {
      return BOOT_UPDATE_ERR_META;
    }
    ret = swap_run(&journal);
    if (ret != BOOT_UPDATE_OK) {
      return ret;
    }
    ret = finalize_install_swap(&journal);
    if (ret != BOOT_UPDATE_OK) {
      return ret;
    }
    *meta = journal;
    return BOOT_UPDATE_OK;
  }

  /* 首次安装或旧 A 不可用：无旧镜像可备份，沿用覆盖拷贝路径，不做 trial */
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

  {
    boot_meta_t next = *meta;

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
    next.trial_boots = 0U;
    next.swap_stage = BOOT_SWAP_STAGE_IDLE;
    next.swap_dir = BOOT_SWAP_DIR_NONE;
    next.copy_progress = 0U;

    if (boot_meta_save(&next) != BOOT_META_OK) {
      return BOOT_UPDATE_ERR_META;
    }
    *meta = next;
  }
  return BOOT_UPDATE_OK;
}

int boot_update_rollback(boot_meta_t *meta)
{
  int check;
  int ret;
  boot_meta_t journal;

  if (meta == NULL) {
    return BOOT_UPDATE_ERR_PARAM;
  }
  if (meta->swap_dir == BOOT_SWAP_DIR_ROLLBACK) {
    return boot_update_resume_swap(meta);
  }
  if (meta->swap_dir != BOOT_SWAP_DIR_NONE) {
    return BOOT_UPDATE_ERR_PARAM;
  }
  if (meta->boot_target != BOOT_TARGET_A ||
      meta->slot_a_state != BOOT_SLOT_STATE_TRIAL) {
    return BOOT_UPDATE_ERR_TRIAL;
  }
  if (meta->slot_b_state != BOOT_SLOT_STATE_VALID) {
    return BOOT_UPDATE_ERR_NO_BACKUP;
  }
  check = check_slot_image(FLASH_APP_B_START, meta->slot_b_size,
                           meta->slot_b_crc16, FLASH_APP_B_SIZE);
  if (check != OTA_PROTO_ERR_OK) {
    return BOOT_UPDATE_ERR_NO_BACKUP;
  }

  journal = *meta;
  journal.swap_stage = BOOT_SWAP_STAGE_A_TO_SCRATCH;
  journal.swap_dir = BOOT_SWAP_DIR_ROLLBACK;
  journal.copy_progress = 0U;
  if (boot_meta_save(&journal) != BOOT_META_OK) {
    return BOOT_UPDATE_ERR_META;
  }
  ret = swap_run(&journal);
  if (ret != BOOT_UPDATE_OK) {
    return ret;
  }
  ret = finalize_rollback_swap(&journal);
  if (ret != BOOT_UPDATE_OK) {
    return ret;
  }
  *meta = journal;
  return BOOT_UPDATE_OK;
}
