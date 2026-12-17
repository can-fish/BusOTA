#include "boot_main.h"

#include "boot_log.h"
#include "boot_meta.h"
#include "boot_update.h"
#include "crc16.h"
#include "flash_layout.h"
#include "main.h"

static const char *target_name(uint8_t target)
{
  switch (target) {
  case BOOT_TARGET_A:
    return "A";
  case BOOT_TARGET_B:
    return "B";
  case BOOT_TARGET_NONE:
    return "NONE";
  default:
    return "?";
  }
}

static void boot_stay(const char *reason)
{
  uint32_t count = 0U;

  boot_log_printf("[BOOT] stay: %s\r\n", reason);
  for (;;) {
    HAL_GPIO_TogglePin(BOOT_LED_GPIO_Port, BOOT_LED_Pin);
    HAL_Delay(500U);
    if (++count >= 2U) {
      count = 0U;
      boot_log_printf("[BOOT] stay: %s\r\n", reason);
    }
  }
}

static int validate_app_a(const boot_meta_t *meta, const char **reason)
{
  uint32_t msp;
  uint32_t reset_vec;
  uint16_t crc;

  if (meta->slot_a_state != BOOT_SLOT_STATE_VALID) {
    *reason = "slot A state not valid";
    return 0;
  }
  if (meta->slot_a_size == 0U || meta->slot_a_size > FLASH_APP_A_SIZE) {
    *reason = "slot A size invalid";
    return 0;
  }

  crc = crc16_ccitt((const uint8_t *)FLASH_APP_A_START,
                    (uint16_t)meta->slot_a_size);
  if (crc != meta->slot_a_crc16) {
    *reason = "slot A crc mismatch";
    return 0;
  }

  msp = *(volatile uint32_t *)FLASH_APP_A_START;
  reset_vec = *(volatile uint32_t *)(FLASH_APP_A_START + 4U);
  if (msp < BOOT_RAM_START || msp > BOOT_RAM_END || (msp & 3U) != 0U) {
    *reason = "slot A bad MSP";
    return 0;
  }
  if (reset_vec < FLASH_APP_A_START || reset_vec >= FLASH_APP_A_END ||
      (reset_vec & 1U) == 0U) {
    *reason = "slot A bad reset vector";
    return 0;
  }
  return 1;
}

static void jump_to_app(uint32_t app_addr)
{
  typedef void (*app_entry_t)(void);
  uint32_t app_msp = *(volatile uint32_t *)app_addr;
  uint32_t app_reset = *(volatile uint32_t *)(app_addr + 4U);

  __disable_irq();
  SysTick->CTRL = 0U;
  SysTick->LOAD = 0U;
  SysTick->VAL = 0U;
  SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
  NVIC->ICER[0] = 0xFFFFFFFFU;
  NVIC->ICPR[0] = 0xFFFFFFFFU;
  HAL_RCC_DeInit();

  SCB->VTOR = app_addr;
  __DSB();
  __ISB();
  __set_MSP(app_msp);
  ((app_entry_t)app_reset)();
  for (;;) {
  }
}

void boot_main_run(void)
{
  boot_meta_t meta;
  uint8_t copy_idx = 0U;
  const char *reason = "unknown";

  boot_log_printf("[BOOT] BusOTA bootloader\r\n");

  if (boot_meta_load(&meta, &copy_idx) != BOOT_META_OK) {
    boot_stay("no valid metadata");
  }

  boot_log_printf("[BOOT] meta copy=%u seq=%lu target=%s\r\n",
             (unsigned int)copy_idx,
             (unsigned long)meta.seq,
             target_name(meta.boot_target));

  if (meta.boot_target == BOOT_TARGET_A) {
    if (!validate_app_a(&meta, &reason)) {
      boot_log_printf("[BOOT] image A invalid: %s\r\n", reason);
      boot_stay("image A invalid");
    }

    boot_log_printf("[BOOT] image A ok size=%lu crc=0x%04X ver=v%u.%u.%u -> jump 0x%08lX\r\n",
               (unsigned long)meta.slot_a_size,
               (unsigned int)meta.slot_a_crc16,
               (unsigned int)meta.slot_a_ver_major,
               (unsigned int)meta.slot_a_ver_minor,
               (unsigned int)meta.slot_a_ver_patch,
               (unsigned long)FLASH_APP_A_START);

    jump_to_app(FLASH_APP_A_START);
  }

  if (meta.boot_target == BOOT_TARGET_B) {
    int ret = boot_update_install_b(&meta);

    if (ret != BOOT_UPDATE_OK) {
      boot_log_printf("[BOOT] copy B->A failed: %s\r\n", boot_update_reason(ret));
      boot_stay("copy B->A failed");
    }
    boot_log_printf("[BOOT] copy B->A ok size=%lu crc=0x%04X ver=v%u.%u.%u -> jump 0x%08lX\r\n",
               (unsigned long)meta.slot_b_size,
               (unsigned int)meta.slot_b_crc16,
               (unsigned int)meta.slot_b_ver_major,
               (unsigned int)meta.slot_b_ver_minor,
               (unsigned int)meta.slot_b_ver_patch,
               (unsigned long)FLASH_APP_A_START);
    jump_to_app(FLASH_APP_A_START);
  }

  boot_stay("boot_target != A");
}
