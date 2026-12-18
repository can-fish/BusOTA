#ifndef BUSOTA_FLASH_LAYOUT_H
#define BUSOTA_FLASH_LAYOUT_H

#include <stdint.h>

/* STM32F103C8T6: 64KB Flash, 1KB page */
#define FLASH_LAYOUT_PAGE_SIZE 1024U

/* W6 布局：Boot 10KB + Meta 2KB（双副本各 1KB 页），App A/B/Param 地址保持不变 */
#define FLASH_BOOT_START 0x08000000UL
#define FLASH_BOOT_SIZE  (10U * 1024U)
#define FLASH_BOOT_END   (FLASH_BOOT_START + FLASH_BOOT_SIZE)

#define FLASH_META_START 0x08002800UL
#define FLASH_META_SIZE  (2U * 1024U)
#define FLASH_META_END   (FLASH_META_START + FLASH_META_SIZE)
#define FLASH_META_COPY0_ADDR 0x08002800UL
#define FLASH_META_COPY1_ADDR 0x08002C00UL

#define FLASH_APP_A_START 0x08003000UL
#define FLASH_APP_A_SIZE  (24U * 1024U)
#define FLASH_APP_A_END   (FLASH_APP_A_START + FLASH_APP_A_SIZE)

#define FLASH_APP_B_START 0x08009000UL
#define FLASH_APP_B_SIZE  (24U * 1024U)
#define FLASH_APP_B_END   (FLASH_APP_B_START + FLASH_APP_B_SIZE)

#define FLASH_PARAM_START 0x0800F000UL
#define FLASH_PARAM_SIZE  (4U * 1024U)
#define FLASH_PARAM_END   (FLASH_PARAM_START + FLASH_PARAM_SIZE)

/* W6 A/B 交换临时页：占用 Param 区最后一页，剩余 3KB Param 可用 */
#define FLASH_SWAP_SCRATCH_ADDR 0x0800FC00UL
#define FLASH_SWAP_SCRATCH_SIZE FLASH_LAYOUT_PAGE_SIZE

/* STM32F103C8T6: 20KB SRAM */
#define BOOT_RAM_START 0x20000000UL
#define BOOT_RAM_END   0x20005000UL

/* Metadata format: fixed 64-byte little-endian struct */
#define BOOT_META_MAGIC   0x41544F42UL  /* "BOTA" in little-endian */
#define BOOT_META_VERSION 2U
#define BOOT_META_SIZE    64U
#define BOOT_META_CRC_LEN 62U
#define BOOT_META_CRC_OFFSET 62U

#define BOOT_TARGET_A    0U
#define BOOT_TARGET_B    1U
#define BOOT_TARGET_NONE 0xFFU

#define BOOT_SLOT_STATE_EMPTY 0U
#define BOOT_SLOT_STATE_VALID 1U
#define BOOT_SLOT_STATE_TRIAL 2U /* W6 试运行：未确认，超次数回滚 */

/* W6 交换方向与阶段日志 */
#define BOOT_SWAP_DIR_NONE     0U
#define BOOT_SWAP_DIR_INSTALL  1U
#define BOOT_SWAP_DIR_ROLLBACK 2U

#define BOOT_SWAP_STAGE_IDLE         0U
#define BOOT_SWAP_STAGE_A_TO_SCRATCH 1U
#define BOOT_SWAP_STAGE_B_TO_A       2U
#define BOOT_SWAP_STAGE_SCRATCH_TO_B 3U

#define BOOT_SWAP_PAGES (FLASH_APP_A_SIZE / FLASH_LAYOUT_PAGE_SIZE)
#define BOOT_TRIAL_MAX_BOOTS 3U

/* Field offsets inside the 64-byte metadata record */
#define BOOT_META_OFF_MAGIC        0U   /* uint32 */
#define BOOT_META_OFF_VERSION      4U   /* uint16 */
#define BOOT_META_OFF_SIZE         6U   /* uint16 */
#define BOOT_META_OFF_SEQ          8U   /* uint32 */
#define BOOT_META_OFF_TARGET       12U  /* uint8  */
#define BOOT_META_OFF_TRIAL_BOOTS  13U  /* uint8  W6 试运行启动次数 */
#define BOOT_META_OFF_A_STATE      14U  /* uint8  */
#define BOOT_META_OFF_B_STATE      15U  /* uint8  */
#define BOOT_META_OFF_A_SIZE       16U  /* uint32 */
#define BOOT_META_OFF_A_CRC16      20U  /* uint16 */
#define BOOT_META_OFF_A_VER_MAJOR  22U  /* uint8  */
#define BOOT_META_OFF_A_VER_MINOR  23U  /* uint8  */
#define BOOT_META_OFF_A_VER_PATCH  24U  /* uint8  */
#define BOOT_META_OFF_SWAP_STAGE   25U  /* uint8  W6 交换阶段 */
#define BOOT_META_OFF_SWAP_DIR     26U  /* uint8  W6 交换方向（0/1/2） */
#define BOOT_META_OFF_RESERVED2    27U  /* 1 byte reserved, always 0 */
#define BOOT_META_OFF_B_SIZE       28U  /* uint32 */
#define BOOT_META_OFF_B_CRC16      32U  /* uint16 */
#define BOOT_META_OFF_B_VER_MAJOR  34U  /* uint8  */
#define BOOT_META_OFF_B_VER_MINOR  35U  /* uint8  */
#define BOOT_META_OFF_B_VER_PATCH  36U  /* uint8  */
#define BOOT_META_OFF_RESERVED3    37U  /* uint8 */
#define BOOT_META_OFF_RESERVED4    38U  /* uint16 */
#define BOOT_META_OFF_COPY_PROGRESS 40U /* uint32 W6: swap page progress 0..24 */
/* 44..61: reserved bytes, always 0 */
#define BOOT_META_OFF_CRC16        62U  /* uint16, CRC16-CCITT over bytes 0..61 */

#endif /* BUSOTA_FLASH_LAYOUT_H */
