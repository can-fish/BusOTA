#include "boot_flash.h"

#include "main.h"
#include "flash_layout.h"

#define FLASH_WAIT_LIMIT 0x000FFFFFU

static int flash_wait_busy(void)
{
  uint32_t timeout = FLASH_WAIT_LIMIT;

  while ((FLASH->SR & FLASH_SR_BSY) != 0U) {
    if (--timeout == 0U) {
      return BOOT_FLASH_ERR_TIMEOUT;
    }
  }
  return BOOT_FLASH_OK;
}

static void flash_clear_flags(void)
{
  FLASH->SR = FLASH_SR_EOP | FLASH_SR_PGERR | FLASH_SR_WRPRTERR;
}

static int flash_unlock(void)
{
  int ret = flash_wait_busy();

  if (ret != BOOT_FLASH_OK) {
    return ret;
  }
  if ((FLASH->CR & FLASH_CR_LOCK) != 0U) {
    FLASH->KEYR = FLASH_KEY1;
    FLASH->KEYR = FLASH_KEY2;
  }
  return ((FLASH->CR & FLASH_CR_LOCK) == 0U) ? BOOT_FLASH_OK : BOOT_FLASH_ERR_PROT;
}

static void flash_lock(void)
{
  FLASH->CR |= FLASH_CR_LOCK;
}

static int region_contains(uint32_t addr, uint32_t len,
                           uint32_t start, uint32_t size)
{
  if (len == 0U || addr < start || addr >= (start + size)) {
    return 0;
  }
  return len <= ((start + size) - addr);
}

int boot_flash_writable(uint32_t addr, uint32_t len)
{
  return region_contains(addr, len, FLASH_META_START, FLASH_META_SIZE) ||
         region_contains(addr, len, FLASH_APP_A_START, FLASH_APP_A_SIZE) ||
         region_contains(addr, len, FLASH_APP_B_START, FLASH_APP_B_SIZE) ||
         region_contains(addr, len, FLASH_SWAP_SCRATCH_ADDR,
                         FLASH_SWAP_SCRATCH_SIZE);
}

int boot_flash_erase_page(uint32_t addr)
{
  uint32_t primask;
  uint32_t i;
  int ret;

  if ((addr % FLASH_LAYOUT_PAGE_SIZE) != 0U ||
      !boot_flash_writable(addr, FLASH_LAYOUT_PAGE_SIZE)) {
    return BOOT_FLASH_ERR_PARAM;
  }

  primask = __get_PRIMASK();
  __disable_irq();

  ret = flash_unlock();
  if (ret == BOOT_FLASH_OK) {
    ret = flash_wait_busy();
  }
  if (ret == BOOT_FLASH_OK) {
    flash_clear_flags();
    FLASH->CR |= FLASH_CR_PER;
    FLASH->AR = addr;
    FLASH->CR |= FLASH_CR_STRT;
    ret = flash_wait_busy();
    FLASH->CR &= ~FLASH_CR_PER;
    if (ret == BOOT_FLASH_OK && (FLASH->SR & (FLASH_SR_PGERR | FLASH_SR_WRPRTERR)) != 0U) {
      ret = BOOT_FLASH_ERR_PROT;
    }
  }
  flash_lock();
  __set_PRIMASK(primask);

  if (ret != BOOT_FLASH_OK) {
    return ret;
  }

  for (i = 0U; i < FLASH_LAYOUT_PAGE_SIZE; i++) {
    if (*(volatile uint8_t *)(addr + i) != 0xFFU) {
      return BOOT_FLASH_ERR_VERIFY;
    }
  }
  return BOOT_FLASH_OK;
}

int boot_flash_write(uint32_t addr, const uint8_t *data, uint32_t len)
{
  uint32_t primask;
  uint32_t i;
  int ret;

  if (data == NULL || len == 0U ||
      (addr & 1U) != 0U || (len & 1U) != 0U ||
      !boot_flash_writable(addr, len)) {
    return BOOT_FLASH_ERR_PARAM;
  }

  primask = __get_PRIMASK();
  __disable_irq();

  ret = flash_unlock();
  for (i = 0U; i < len && ret == BOOT_FLASH_OK; i += 2U) {
    uint16_t halfword = (uint16_t)((uint16_t)data[i] |
                                   ((uint16_t)data[i + 1U] << 8));
    ret = flash_wait_busy();
    if (ret == BOOT_FLASH_OK) {
      flash_clear_flags();
      FLASH->CR |= FLASH_CR_PG;
      *(volatile uint16_t *)(addr + i) = halfword;
      ret = flash_wait_busy();
      FLASH->CR &= ~FLASH_CR_PG;
      if (ret == BOOT_FLASH_OK && (FLASH->SR & (FLASH_SR_PGERR | FLASH_SR_WRPRTERR)) != 0U) {
        ret = BOOT_FLASH_ERR_PROT;
      }
    }
  }
  flash_lock();
  __set_PRIMASK(primask);

  if (ret != BOOT_FLASH_OK) {
    return ret;
  }
  for (i = 0U; i < len; i++) {
    if (*(volatile uint8_t *)(addr + i) != data[i]) {
      return BOOT_FLASH_ERR_VERIFY;
    }
  }
  return BOOT_FLASH_OK;
}

void boot_flash_read(uint32_t addr, uint8_t *out, uint32_t len)
{
  uint32_t i;

  if (out == NULL) {
    return;
  }
  for (i = 0U; i < len; i++) {
    out[i] = *(volatile uint8_t *)(addr + i);
  }
}
