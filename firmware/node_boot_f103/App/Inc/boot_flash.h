#ifndef BUSOTA_BOOT_FLASH_H
#define BUSOTA_BOOT_FLASH_H

#include <stdint.h>

#define BOOT_FLASH_OK          0
#define BOOT_FLASH_ERR_PARAM   (-1)
#define BOOT_FLASH_ERR_TIMEOUT (-2)
#define BOOT_FLASH_ERR_VERIFY  (-3)
#define BOOT_FLASH_ERR_PROT    (-4)

/* 允许操作 Meta（0x08002000..0x08002FFF）、App A（0x08003000..0x08008FFF）、
 * App B（0x08009000..0x0800EFFF）；Boot 区与 Param 区仍不可写。
 * W3 阶段仅开放 Meta，W4 扩展 A/B 供节点 App 写 B 与 Bootloader 搬运 B->A。 */
int boot_flash_erase_page(uint32_t addr);
int boot_flash_write(uint32_t addr, const uint8_t *data, uint32_t len);
void boot_flash_read(uint32_t addr, uint8_t *out, uint32_t len);
int boot_flash_writable(uint32_t addr, uint32_t len);

#endif /* BUSOTA_BOOT_FLASH_H */
