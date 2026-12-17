#ifndef BUSOTA_FLASH_LAYOUT_H
#define BUSOTA_FLASH_LAYOUT_H

#include <stdint.h>

/* STM32F103C8T6: 64KB Flash, 1KB page */
#define FLASH_LAYOUT_PAGE_SIZE 1024U

#define FLASH_BOOT_START 0x08000000UL
#define FLASH_BOOT_SIZE  (8U * 1024U)
#define FLASH_BOOT_END   (FLASH_BOOT_START + FLASH_BOOT_SIZE)

#define FLASH_META_START 0x08002000UL
#define FLASH_META_SIZE  (4U * 1024U)
#define FLASH_META_END   (FLASH_META_START + FLASH_META_SIZE)
#define FLASH_META_COPY0_ADDR 0x08002000UL
#define FLASH_META_COPY1_ADDR 0x08002400UL

#define FLASH_APP_A_START 0x08003000UL
#define FLASH_APP_A_SIZE  (24U * 1024U)
#define FLASH_APP_A_END   (FLASH_APP_A_START + FLASH_APP_A_SIZE)

#define FLASH_APP_B_START 0x08009000UL
#define FLASH_APP_B_SIZE  (24U * 1024U)
#define FLASH_APP_B_END   (FLASH_APP_B_START + FLASH_APP_B_SIZE)

#define FLASH_PARAM_START 0x0800F000UL
#define FLASH_PARAM_SIZE  (4U * 1024U)
#define FLASH_PARAM_END   (FLASH_PARAM_START + FLASH_PARAM_SIZE)

/* STM32F103C8T6: 20KB SRAM */
#define BOOT_RAM_START 0x20000000UL
#define BOOT_RAM_END   0x20005000UL

/* Metadata format: fixed 64-byte little-endian struct */
#define BOOT_META_MAGIC   0x41544F42UL  /* "BOTA" in little-endian */
#define BOOT_META_VERSION 1U
#define BOOT_META_SIZE    64U
#define BOOT_META_CRC_LEN 62U
#define BOOT_META_CRC_OFFSET 62U

#define BOOT_TARGET_A    0U
#define BOOT_TARGET_B    1U
#define BOOT_TARGET_NONE 0xFFU

#define BOOT_SLOT_STATE_EMPTY 0U
#define BOOT_SLOT_STATE_VALID 1U

/* Field offsets inside the 64-byte metadata record */
#define BOOT_META_OFF_MAGIC        0U   /* uint32 */
#define BOOT_META_OFF_VERSION      4U   /* uint16 */
#define BOOT_META_OFF_SIZE         6U   /* uint16 */
#define BOOT_META_OFF_SEQ          8U   /* uint32 */
#define BOOT_META_OFF_TARGET       12U  /* uint8  */
#define BOOT_META_OFF_RESERVED0    13U  /* uint8  */
#define BOOT_META_OFF_A_STATE      14U  /* uint8  */
#define BOOT_META_OFF_B_STATE      15U  /* uint8  */
#define BOOT_META_OFF_A_SIZE       16U  /* uint32 */
#define BOOT_META_OFF_A_CRC16      20U  /* uint16 */
#define BOOT_META_OFF_A_VER_MAJOR  22U  /* uint8  */
#define BOOT_META_OFF_A_VER_MINOR  23U  /* uint8  */
#define BOOT_META_OFF_A_VER_PATCH  24U  /* uint8  */
#define BOOT_META_OFF_RESERVED1    25U  /* uint8  */
#define BOOT_META_OFF_RESERVED2    26U  /* uint16 */
#define BOOT_META_OFF_B_SIZE       28U  /* uint32 */
#define BOOT_META_OFF_B_CRC16      32U  /* uint16 */
#define BOOT_META_OFF_B_VER_MAJOR  34U  /* uint8  */
#define BOOT_META_OFF_B_VER_MINOR  35U  /* uint8  */
#define BOOT_META_OFF_B_VER_PATCH  36U  /* uint8  */
#define BOOT_META_OFF_RESERVED3    37U  /* uint8  */
#define BOOT_META_OFF_RESERVED4    38U  /* uint16 */
#define BOOT_META_OFF_COPY_PROGRESS 40U /* uint32 */
/* 44..61: reserved bytes, always 0 */
#define BOOT_META_OFF_CRC16        62U  /* uint16, CRC16-CCITT over bytes 0..61 */

#endif /* BUSOTA_FLASH_LAYOUT_H */
