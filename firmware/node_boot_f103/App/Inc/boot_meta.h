#ifndef BUSOTA_BOOT_META_H
#define BUSOTA_BOOT_META_H

#include <stdint.h>

#define BOOT_META_OK            0
#define BOOT_META_ERR_PARAM     (-1)
#define BOOT_META_ERR_SIZE      (-2)
#define BOOT_META_ERR_MAGIC     (-3)
#define BOOT_META_ERR_VERSION   (-4)
#define BOOT_META_ERR_CRC       (-5)
#define BOOT_META_ERR_TARGET    (-6)
#define BOOT_META_ERR_NO_VALID  (-7)
#define BOOT_META_ERR_FLASH     (-8)
#define BOOT_META_ERR_STATE     (-9)

typedef struct {
    uint32_t seq;
    uint8_t boot_target;
    uint8_t slot_a_state;
    uint8_t slot_b_state;
    uint32_t slot_a_size;
    uint16_t slot_a_crc16;
    uint8_t slot_a_ver_major;
    uint8_t slot_a_ver_minor;
    uint8_t slot_a_ver_patch;
    uint32_t slot_b_size;
    uint16_t slot_b_crc16;
    uint8_t slot_b_ver_major;
    uint8_t slot_b_ver_minor;
    uint8_t slot_b_ver_patch;
    uint32_t copy_progress; /* W6: A/B swap page progress 0..BOOT_SWAP_PAGES */
    uint8_t trial_boots;    /* W6: TRIAL slot boot attempts */
    uint8_t swap_stage;     /* W6: BOOT_SWAP_STAGE_* */
    uint8_t swap_dir;       /* W6: BOOT_SWAP_DIR_* */
} boot_meta_t;

void boot_meta_default(boot_meta_t *meta);

/* 将结构编码成 64 字节固定布局（含末尾 CRC16），out_len 至少 BOOT_META_SIZE */
int boot_meta_encode(const boot_meta_t *meta, uint8_t *out, uint32_t out_len);

/* 解码并校验 magic/version/size/target/state/swap/CRC16，失败返回对应负错误码 */
int boot_meta_decode(const uint8_t *buf, uint32_t len, boot_meta_t *meta);

/* 读取 copy0/copy1，返回有效且 seq 最大的一份；copy_idx 输出 0 或 1 */
int boot_meta_load(boot_meta_t *meta, uint8_t *copy_idx);

/* 写入另一份副本（先擦目标页→写入→回读校验），seq 自动取当前有效最大值+1 */
int boot_meta_save(const boot_meta_t *meta);

#endif /* BUSOTA_BOOT_META_H */
