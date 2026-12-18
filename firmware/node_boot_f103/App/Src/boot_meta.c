#include "boot_meta.h"

#include "boot_flash.h"
#include "crc16.h"
#include "flash_layout.h"

#include <string.h>

static void put_u16(uint8_t *buf, uint32_t off, uint16_t value)
{
    buf[off] = (uint8_t)(value & 0xFFU);
    buf[off + 1U] = (uint8_t)((value >> 8) & 0xFFU);
}

static void put_u32(uint8_t *buf, uint32_t off, uint32_t value)
{
    buf[off] = (uint8_t)(value & 0xFFU);
    buf[off + 1U] = (uint8_t)((value >> 8) & 0xFFU);
    buf[off + 2U] = (uint8_t)((value >> 16) & 0xFFU);
    buf[off + 3U] = (uint8_t)((value >> 24) & 0xFFU);
}

static uint16_t get_u16(const uint8_t *buf, uint32_t off)
{
    return (uint16_t)((uint16_t)buf[off] | ((uint16_t)buf[off + 1U] << 8));
}

static uint32_t get_u32(const uint8_t *buf, uint32_t off)
{
    return (uint32_t)buf[off] |
           ((uint32_t)buf[off + 1U] << 8) |
           ((uint32_t)buf[off + 2U] << 16) |
           ((uint32_t)buf[off + 3U] << 24);
}

static int target_valid(uint8_t target)
{
    return target == BOOT_TARGET_A ||
           target == BOOT_TARGET_B ||
           target == BOOT_TARGET_NONE;
}

void boot_meta_default(boot_meta_t *meta)
{
    if (meta == NULL) {
        return;
    }
    memset(meta, 0, sizeof(*meta));
    meta->boot_target = BOOT_TARGET_NONE;
    meta->slot_a_state = BOOT_SLOT_STATE_EMPTY;
    meta->slot_b_state = BOOT_SLOT_STATE_EMPTY;
}

int boot_meta_encode(const boot_meta_t *meta, uint8_t *out, uint32_t out_len)
{
    uint16_t crc;

    if (meta == NULL || out == NULL || out_len < BOOT_META_SIZE) {
        return BOOT_META_ERR_PARAM;
    }
    if (!target_valid(meta->boot_target)) {
        return BOOT_META_ERR_TARGET;
    }
    if (meta->slot_a_size > FLASH_APP_A_SIZE ||
        meta->slot_b_size > FLASH_APP_B_SIZE) {
        return BOOT_META_ERR_SIZE;
    }
    if (meta->slot_a_state > BOOT_SLOT_STATE_TRIAL ||
        meta->slot_b_state > BOOT_SLOT_STATE_TRIAL) {
        return BOOT_META_ERR_STATE;
    }
    if (meta->swap_dir > BOOT_SWAP_DIR_ROLLBACK ||
        meta->swap_stage > BOOT_SWAP_STAGE_SCRATCH_TO_B ||
        meta->copy_progress > BOOT_SWAP_PAGES) {
        return BOOT_META_ERR_PARAM;
    }

    memset(out, 0, BOOT_META_SIZE);
    put_u32(out, BOOT_META_OFF_MAGIC, BOOT_META_MAGIC);
    put_u16(out, BOOT_META_OFF_VERSION, (uint16_t)BOOT_META_VERSION);
    put_u16(out, BOOT_META_OFF_SIZE, (uint16_t)BOOT_META_SIZE);
    put_u32(out, BOOT_META_OFF_SEQ, meta->seq);
    out[BOOT_META_OFF_TARGET] = meta->boot_target;
    out[BOOT_META_OFF_TRIAL_BOOTS] = meta->trial_boots;
    out[BOOT_META_OFF_A_STATE] = meta->slot_a_state;
    out[BOOT_META_OFF_B_STATE] = meta->slot_b_state;
    put_u32(out, BOOT_META_OFF_A_SIZE, meta->slot_a_size);
    put_u16(out, BOOT_META_OFF_A_CRC16, meta->slot_a_crc16);
    out[BOOT_META_OFF_A_VER_MAJOR] = meta->slot_a_ver_major;
    out[BOOT_META_OFF_A_VER_MINOR] = meta->slot_a_ver_minor;
    out[BOOT_META_OFF_A_VER_PATCH] = meta->slot_a_ver_patch;
    put_u32(out, BOOT_META_OFF_B_SIZE, meta->slot_b_size);
    put_u16(out, BOOT_META_OFF_B_CRC16, meta->slot_b_crc16);
    out[BOOT_META_OFF_B_VER_MAJOR] = meta->slot_b_ver_major;
    out[BOOT_META_OFF_B_VER_MINOR] = meta->slot_b_ver_minor;
    out[BOOT_META_OFF_B_VER_PATCH] = meta->slot_b_ver_patch;
    out[BOOT_META_OFF_SWAP_STAGE] = meta->swap_stage;
    out[BOOT_META_OFF_SWAP_DIR] = meta->swap_dir;
    put_u32(out, BOOT_META_OFF_COPY_PROGRESS, meta->copy_progress);

    crc = crc16_ccitt(out, (uint16_t)BOOT_META_CRC_LEN);
    put_u16(out, BOOT_META_OFF_CRC16, crc);
    return BOOT_META_OK;
}

int boot_meta_decode(const uint8_t *buf, uint32_t len, boot_meta_t *meta)
{
    uint16_t crc;
    uint8_t target;

    if (buf == NULL || meta == NULL || len < BOOT_META_SIZE) {
        return BOOT_META_ERR_PARAM;
    }
    if (get_u32(buf, BOOT_META_OFF_MAGIC) != BOOT_META_MAGIC) {
        return BOOT_META_ERR_MAGIC;
    }
    if (get_u16(buf, BOOT_META_OFF_VERSION) != BOOT_META_VERSION) {
        return BOOT_META_ERR_VERSION;
    }
    if (get_u16(buf, BOOT_META_OFF_SIZE) != BOOT_META_SIZE) {
        return BOOT_META_ERR_SIZE;
    }
    target = buf[BOOT_META_OFF_TARGET];
    if (!target_valid(target)) {
        return BOOT_META_ERR_TARGET;
    }
    crc = crc16_ccitt(buf, (uint16_t)BOOT_META_CRC_LEN);
    if (crc != get_u16(buf, BOOT_META_OFF_CRC16)) {
        return BOOT_META_ERR_CRC;
    }

    memset(meta, 0, sizeof(*meta));
    meta->seq = get_u32(buf, BOOT_META_OFF_SEQ);
    meta->boot_target = target;
    meta->trial_boots = buf[BOOT_META_OFF_TRIAL_BOOTS];
    meta->slot_a_state = buf[BOOT_META_OFF_A_STATE];
    meta->slot_b_state = buf[BOOT_META_OFF_B_STATE];
    meta->slot_a_size = get_u32(buf, BOOT_META_OFF_A_SIZE);
    meta->slot_a_crc16 = get_u16(buf, BOOT_META_OFF_A_CRC16);
    meta->slot_a_ver_major = buf[BOOT_META_OFF_A_VER_MAJOR];
    meta->slot_a_ver_minor = buf[BOOT_META_OFF_A_VER_MINOR];
    meta->slot_a_ver_patch = buf[BOOT_META_OFF_A_VER_PATCH];
    meta->slot_b_size = get_u32(buf, BOOT_META_OFF_B_SIZE);
    meta->slot_b_crc16 = get_u16(buf, BOOT_META_OFF_B_CRC16);
    meta->slot_b_ver_major = buf[BOOT_META_OFF_B_VER_MAJOR];
    meta->slot_b_ver_minor = buf[BOOT_META_OFF_B_VER_MINOR];
    meta->slot_b_ver_patch = buf[BOOT_META_OFF_B_VER_PATCH];
    meta->swap_stage = buf[BOOT_META_OFF_SWAP_STAGE];
    meta->swap_dir = buf[BOOT_META_OFF_SWAP_DIR];
    meta->copy_progress = get_u32(buf, BOOT_META_OFF_COPY_PROGRESS);
    if (meta->slot_a_state > BOOT_SLOT_STATE_TRIAL ||
        meta->slot_b_state > BOOT_SLOT_STATE_TRIAL) {
        return BOOT_META_ERR_STATE;
    }
    if (meta->swap_dir > BOOT_SWAP_DIR_ROLLBACK ||
        meta->swap_stage > BOOT_SWAP_STAGE_SCRATCH_TO_B ||
        meta->copy_progress > BOOT_SWAP_PAGES) {
        return BOOT_META_ERR_PARAM;
    }
    return BOOT_META_OK;
}

static int read_copy(uint8_t copy_idx, boot_meta_t *meta)
{
    uint8_t buf[BOOT_META_SIZE];
    uint32_t addr;

    if (copy_idx == 0U) {
        addr = FLASH_META_COPY0_ADDR;
    } else if (copy_idx == 1U) {
        addr = FLASH_META_COPY1_ADDR;
    } else {
        return BOOT_META_ERR_PARAM;
    }
    boot_flash_read(addr, buf, BOOT_META_SIZE);
    return boot_meta_decode(buf, BOOT_META_SIZE, meta);
}

int boot_meta_load(boot_meta_t *meta, uint8_t *copy_idx)
{
    boot_meta_t m0;
    boot_meta_t m1;
    int r0;
    int r1;

    if (meta == NULL) {
        return BOOT_META_ERR_PARAM;
    }
    r0 = read_copy(0U, &m0);
    r1 = read_copy(1U, &m1);

    if (r0 == BOOT_META_OK && r1 == BOOT_META_OK) {
        if (m1.seq > m0.seq) {
            *meta = m1;
            if (copy_idx != NULL) {
                *copy_idx = 1U;
            }
        } else {
            *meta = m0;
            if (copy_idx != NULL) {
                *copy_idx = 0U;
            }
        }
        return BOOT_META_OK;
    }
    if (r0 == BOOT_META_OK) {
        *meta = m0;
        if (copy_idx != NULL) {
            *copy_idx = 0U;
        }
        return BOOT_META_OK;
    }
    if (r1 == BOOT_META_OK) {
        *meta = m1;
        if (copy_idx != NULL) {
            *copy_idx = 1U;
        }
        return BOOT_META_OK;
    }
    return BOOT_META_ERR_NO_VALID;
}

int boot_meta_save(const boot_meta_t *meta)
{
    boot_meta_t c0;
    boot_meta_t c1;
    boot_meta_t m;
    boot_meta_t verify;
    uint8_t buf[BOOT_META_SIZE];
    uint8_t target_copy;
    uint32_t addr;
    uint32_t max_seq = 0U;
    int v0;
    int v1;
    int ret;

    if (meta == NULL) {
        return BOOT_META_ERR_PARAM;
    }
    v0 = (read_copy(0U, &c0) == BOOT_META_OK) ? 1 : 0;
    v1 = (read_copy(1U, &c1) == BOOT_META_OK) ? 1 : 0;

    if (v0 && v1) {
        if (c0.seq <= c1.seq) {
            max_seq = c1.seq;
            target_copy = 0U;
        } else {
            max_seq = c0.seq;
            target_copy = 1U;
        }
    } else if (v0) {
        max_seq = c0.seq;
        target_copy = 1U;
    } else if (v1) {
        max_seq = c1.seq;
        target_copy = 0U;
    } else {
        max_seq = 0U;
        target_copy = 0U;
    }

    m = *meta;
    m.seq = max_seq + 1U;
    ret = boot_meta_encode(&m, buf, sizeof(buf));
    if (ret != BOOT_META_OK) {
        return ret;
    }

    addr = (target_copy == 0U) ? FLASH_META_COPY0_ADDR : FLASH_META_COPY1_ADDR;
    ret = boot_flash_erase_page(addr);
    if (ret != BOOT_FLASH_OK) {
        return BOOT_META_ERR_FLASH;
    }
    ret = boot_flash_write(addr, buf, BOOT_META_SIZE);
    if (ret != BOOT_FLASH_OK) {
        return BOOT_META_ERR_FLASH;
    }
    boot_flash_read(addr, buf, BOOT_META_SIZE);
    if (boot_meta_decode(buf, BOOT_META_SIZE, &verify) != BOOT_META_OK ||
        verify.seq != m.seq) {
        return BOOT_META_ERR_FLASH;
    }
    return BOOT_META_OK;
}
