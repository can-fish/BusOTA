#ifndef BUSOTA_APP_FLASH_H
#define BUSOTA_APP_FLASH_H

#define APP_FLASH_CONFIRM_DELAY_MS 1000U /* 启动后稳定运行时间，满足后才确认 TRIAL */

#include <stdint.h>

/* App B 区（0x08009000..0x0800EFFF）写入与元数据请求。
 * 复用 node_boot_f103 的 boot_flash/boot_meta 实现，保证与 Bootloader 同一套 Flash/元数据逻辑。 */

/* 开始一轮 OTA 接收：清空页擦除记录 */
int app_flash_begin_update(void);

/* 从 App B 区偏移 offset 写入 len 字节（offset 必须偶数，允许跨 1KB 页、len<=6 或任意）
 * 按半字写入，最后一字节为奇数时高字节补 0xFF；成功返回 0，失败返回 BOOT_FLASH_ERR_* */
int app_flash_write_b(uint32_t offset, const uint8_t *data, uint8_t len);

/* 读取 App B 区，成功返回 0，越界返回负值 */
int app_flash_read_b(uint32_t offset, uint8_t *out, uint32_t len);

/* 写元数据：boot_target=B、slot B TRIAL + size/crc/版本，保留 slot A 旧信息与 seq 递增；
 * 清零试运行/交换字段。返回 BOOT_META_OK(0) 或 BOOT_META_ERR_* */
int app_flash_save_meta_b(uint32_t size, uint16_t crc16,
                          uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch);

/* W6 试运行确认：仅当 target=A、slot A=TRIAL 且版本与运行 App 一致时，
 * 将 A 置 VALID、清 trial_boots、清 B 备份信息；重复调用幂等。
 * 返回 BOOT_META_OK(0) 或 BOOT_META_ERR_*（版本不匹配返回 BOOT_META_ERR_VERSION）。 */
int app_flash_confirm_a(uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch);

#endif /* BUSOTA_APP_FLASH_H */
