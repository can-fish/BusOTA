#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "boot_meta.h"
#include "boot_flash.h"
#include "crc16.h"
#include "flash_layout.h"

static int checks = 0;
static int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        checks++;                                                       \
        if (!(cond)) {                                                  \
            failures++;                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                               \
    } while (0)

static uint8_t mock_meta[FLASH_META_SIZE];
static int mock_fail_erase;
static int mock_fail_write;
static int mock_erase_count;
static int mock_write_count;

int boot_flash_erase_page(uint32_t addr)
{
    if (addr < FLASH_META_START ||
        addr + FLASH_LAYOUT_PAGE_SIZE > FLASH_META_END ||
        ((addr - FLASH_META_START) % FLASH_LAYOUT_PAGE_SIZE) != 0U) {
        return BOOT_FLASH_ERR_PARAM;
    }
    if (mock_fail_erase) {
        return BOOT_FLASH_ERR_TIMEOUT;
    }
    memset(mock_meta + (addr - FLASH_META_START), 0xFF, FLASH_LAYOUT_PAGE_SIZE);
    mock_erase_count++;
    return BOOT_FLASH_OK;
}

int boot_flash_write(uint32_t addr, const uint8_t *data, uint32_t len)
{
    if (data == NULL || len == 0U || (len & 1U) != 0U ||
        addr < FLASH_META_START ||
        addr + len > FLASH_META_END ||
        ((addr - FLASH_META_START) % 2U) != 0U) {
        return BOOT_FLASH_ERR_PARAM;
    }
    if (mock_fail_write) {
        return BOOT_FLASH_ERR_TIMEOUT;
    }
    memcpy(mock_meta + (addr - FLASH_META_START), data, len);
    mock_write_count++;
    return BOOT_FLASH_OK;
}

void boot_flash_read(uint32_t addr, uint8_t *out, uint32_t len)
{
    if (out == NULL) {
        return;
    }
    if (addr < FLASH_META_START || addr + len > FLASH_META_END) {
        memset(out, 0xFF, len);
        return;
    }
    memcpy(out, mock_meta + (addr - FLASH_META_START), len);
}

static void mock_reset(void)
{
    memset(mock_meta, 0xFF, sizeof(mock_meta));
    mock_fail_erase = 0;
    mock_fail_write = 0;
    mock_erase_count = 0;
    mock_write_count = 0;
}

static void make_valid_meta(boot_meta_t *m)
{
    memset(m, 0, sizeof(*m));
    m->seq = 7U;
    m->boot_target = BOOT_TARGET_A;
    m->slot_a_state = BOOT_SLOT_STATE_VALID;
    m->slot_b_state = BOOT_SLOT_STATE_EMPTY;
    m->slot_a_size = 15956U;
    m->slot_a_crc16 = 0x1234U;
    m->slot_a_ver_major = 0U;
    m->slot_a_ver_minor = 2U;
    m->slot_a_ver_patch = 0U;
    m->slot_b_size = 0U;
    m->slot_b_crc16 = 0U;
    m->copy_progress = 7U;
    m->trial_boots = 2U;
    m->swap_stage = BOOT_SWAP_STAGE_B_TO_A;
    m->swap_dir = BOOT_SWAP_DIR_INSTALL;
}

static uint16_t rd_u16(const uint8_t *buf, uint32_t off)
{
    return (uint16_t)((uint16_t)buf[off] | ((uint16_t)buf[off + 1U] << 8));
}

static void test_meta_codec(void)
{
    boot_meta_t tx;
    boot_meta_t rx;
    uint8_t buf[BOOT_META_SIZE];
    uint32_t i;

    make_valid_meta(&tx);
    CHECK(boot_meta_encode(&tx, buf, sizeof(buf)) == BOOT_META_OK);
    CHECK(buf[0] == 'B' && buf[1] == 'O' && buf[2] == 'T' && buf[3] == 'A');
    CHECK(rd_u16(buf, BOOT_META_OFF_VERSION) == BOOT_META_VERSION);
    CHECK(rd_u16(buf, BOOT_META_OFF_SIZE) == BOOT_META_SIZE);
    CHECK(rd_u16(buf, BOOT_META_OFF_CRC16) == crc16_ccitt(buf, BOOT_META_CRC_LEN));
    for (i = 44U; i < 62U; i++) {
        CHECK(buf[i] == 0U);
    }

    memset(&rx, 0, sizeof(rx));
    CHECK(boot_meta_decode(buf, sizeof(buf), &rx) == BOOT_META_OK);
    CHECK(rx.seq == tx.seq);
    CHECK(rx.boot_target == tx.boot_target);
    CHECK(rx.slot_a_state == tx.slot_a_state);
    CHECK(rx.slot_a_size == tx.slot_a_size);
    CHECK(rx.slot_a_crc16 == tx.slot_a_crc16);
    CHECK(rx.slot_a_ver_major == 0U && rx.slot_a_ver_minor == 2U && rx.slot_a_ver_patch == 0U);
    CHECK(rx.copy_progress == tx.copy_progress);
    CHECK(rx.trial_boots == tx.trial_boots);
    CHECK(rx.swap_stage == tx.swap_stage);
    CHECK(rx.swap_dir == tx.swap_dir);
    CHECK(buf[BOOT_META_OFF_TRIAL_BOOTS] == 2U);
    CHECK(buf[BOOT_META_OFF_SWAP_STAGE] == BOOT_SWAP_STAGE_B_TO_A);
    CHECK(buf[BOOT_META_OFF_SWAP_DIR] == BOOT_SWAP_DIR_INSTALL);

    /* target=none 允许 slot A 为空 */
    make_valid_meta(&tx);
    tx.boot_target = BOOT_TARGET_NONE;
    tx.slot_a_state = BOOT_SLOT_STATE_EMPTY;
    tx.slot_a_size = 0U;
    tx.slot_a_crc16 = 0U;
    CHECK(boot_meta_encode(&tx, buf, sizeof(buf)) == BOOT_META_OK);
    CHECK(boot_meta_decode(buf, sizeof(buf), &rx) == BOOT_META_OK);
    CHECK(rx.boot_target == BOOT_TARGET_NONE);
    CHECK(rx.slot_a_state == BOOT_SLOT_STATE_EMPTY);

    /* 参数与编码错误 */
    make_valid_meta(&tx);
    CHECK(boot_meta_encode(NULL, buf, sizeof(buf)) == BOOT_META_ERR_PARAM);
    CHECK(boot_meta_encode(&tx, NULL, sizeof(buf)) == BOOT_META_ERR_PARAM);
    CHECK(boot_meta_encode(&tx, buf, BOOT_META_SIZE - 1U) == BOOT_META_ERR_PARAM);
    tx.boot_target = 7U;
    CHECK(boot_meta_encode(&tx, buf, sizeof(buf)) == BOOT_META_ERR_TARGET);
    make_valid_meta(&tx);
    tx.slot_a_size = FLASH_APP_A_SIZE + 1U;
    CHECK(boot_meta_encode(&tx, buf, sizeof(buf)) == BOOT_META_ERR_SIZE);
    make_valid_meta(&tx);
    tx.slot_a_state = 9U;
    CHECK(boot_meta_encode(&tx, buf, sizeof(buf)) == BOOT_META_ERR_STATE);
    make_valid_meta(&tx);
    tx.swap_dir = 3U;
    CHECK(boot_meta_encode(&tx, buf, sizeof(buf)) == BOOT_META_ERR_PARAM);
    make_valid_meta(&tx);
    tx.copy_progress = BOOT_SWAP_PAGES + 1U;
    CHECK(boot_meta_encode(&tx, buf, sizeof(buf)) == BOOT_META_ERR_PARAM);

    /* 解码错误分类 */
    CHECK(boot_meta_decode(NULL, sizeof(buf), &rx) == BOOT_META_ERR_PARAM);
    make_valid_meta(&tx);
    CHECK(boot_meta_encode(&tx, buf, sizeof(buf)) == BOOT_META_OK);
    CHECK(boot_meta_decode(buf, sizeof(buf), NULL) == BOOT_META_ERR_PARAM);
    CHECK(boot_meta_decode(buf, BOOT_META_SIZE - 1U, &rx) == BOOT_META_ERR_PARAM);
    {
        uint8_t bad[BOOT_META_SIZE];
        memcpy(bad, buf, sizeof(bad));
        bad[0] ^= 0x01U;
        CHECK(boot_meta_decode(bad, sizeof(bad), &rx) == BOOT_META_ERR_MAGIC);
        memcpy(bad, buf, sizeof(bad));
        bad[BOOT_META_OFF_VERSION] ^= 0x01U;
        CHECK(boot_meta_decode(bad, sizeof(bad), &rx) == BOOT_META_ERR_VERSION);
        memcpy(bad, buf, sizeof(bad));
        bad[BOOT_META_OFF_SIZE] ^= 0x01U;
        CHECK(boot_meta_decode(bad, sizeof(bad), &rx) == BOOT_META_ERR_SIZE);
        memcpy(bad, buf, sizeof(bad));
        bad[BOOT_META_OFF_TARGET] = 7U;
        CHECK(boot_meta_decode(bad, sizeof(bad), &rx) == BOOT_META_ERR_TARGET);
        memcpy(bad, buf, sizeof(bad));
        bad[BOOT_META_OFF_SEQ] ^= 0x01U;
        CHECK(boot_meta_decode(bad, sizeof(bad), &rx) == BOOT_META_ERR_CRC);
        memcpy(bad, buf, sizeof(bad));
        bad[BOOT_META_OFF_CRC16] ^= 0x01U;
        CHECK(boot_meta_decode(bad, sizeof(bad), &rx) == BOOT_META_ERR_CRC);
        /* 状态/交换字段非法：重新计算 CRC 后应返回状态/参数错误 */
        memcpy(bad, buf, sizeof(bad));
        bad[BOOT_META_OFF_A_STATE] = 9U;
        {
            uint16_t crc = crc16_ccitt(bad, BOOT_META_CRC_LEN);
            bad[BOOT_META_OFF_CRC16] = (uint8_t)(crc & 0xFFU);
            bad[BOOT_META_OFF_CRC16 + 1U] = (uint8_t)((crc >> 8) & 0xFFU);
        }
        CHECK(boot_meta_decode(bad, sizeof(bad), &rx) == BOOT_META_ERR_STATE);
        memcpy(bad, buf, sizeof(bad));
        bad[BOOT_META_OFF_SWAP_DIR] = 3U;
        {
            uint16_t crc = crc16_ccitt(bad, BOOT_META_CRC_LEN);
            bad[BOOT_META_OFF_CRC16] = (uint8_t)(crc & 0xFFU);
            bad[BOOT_META_OFF_CRC16 + 1U] = (uint8_t)((crc >> 8) & 0xFFU);
        }
        CHECK(boot_meta_decode(bad, sizeof(bad), &rx) == BOOT_META_ERR_PARAM);
    }
}

static void test_meta_load_and_save(void)
{
    boot_meta_t in;
    boot_meta_t out;
    boot_meta_t raw;
    uint8_t copy_idx = 9U;
    uint8_t raw_buf[BOOT_META_SIZE];

    mock_reset();
    make_valid_meta(&in);
    in.seq = 99U;

    /* 空 Flash：load 失败；save 写到 copy0 且 seq 从 1 开始 */
    CHECK(boot_meta_load(&out, &copy_idx) == BOOT_META_ERR_NO_VALID);
    CHECK(boot_meta_save(&in) == BOOT_META_OK);
    CHECK(mock_erase_count == 1);
    CHECK(mock_write_count == 1);
    CHECK(boot_meta_load(&out, &copy_idx) == BOOT_META_OK);
    CHECK(copy_idx == 0U);
    CHECK(out.seq == 1U);
    CHECK(out.boot_target == BOOT_TARGET_A);
    CHECK(out.slot_a_size == in.slot_a_size);
    CHECK(out.slot_a_crc16 == in.slot_a_crc16);

    /* 再写一次应写 copy1，seq=2，并保留 copy0 作后备 */
    CHECK(boot_meta_save(&in) == BOOT_META_OK);
    CHECK(boot_meta_load(&out, &copy_idx) == BOOT_META_OK);
    CHECK(copy_idx == 1U);
    CHECK(out.seq == 2U);
    boot_flash_read(FLASH_META_COPY0_ADDR, raw_buf, BOOT_META_SIZE);
    CHECK(boot_meta_decode(raw_buf, BOOT_META_SIZE, &raw) == BOOT_META_OK);
    CHECK(raw.seq == 1U);

    /* 擦掉最新 copy1 页，load 自动回退 copy0 */
    CHECK(boot_flash_erase_page(FLASH_META_COPY1_ADDR) == BOOT_FLASH_OK);
    CHECK(boot_meta_load(&out, &copy_idx) == BOOT_META_OK);
    CHECK(copy_idx == 0U);
    CHECK(out.seq == 1U);

    /* copy0 有效、copy1 损坏时 save 写 copy1 并接续 seq */
    {
        uint8_t junk[BOOT_META_SIZE];
        memset(junk, 0xAA, sizeof(junk));
        CHECK(boot_flash_write(FLASH_META_COPY1_ADDR, junk, sizeof(junk)) == BOOT_FLASH_OK);
        CHECK(boot_meta_load(&out, &copy_idx) == BOOT_META_OK);
        CHECK(copy_idx == 0U);
        CHECK(boot_meta_save(&in) == BOOT_META_OK);
        CHECK(boot_meta_load(&out, &copy_idx) == BOOT_META_OK);
        CHECK(copy_idx == 1U);
        CHECK(out.seq == 2U);
    }

    /* 最后一份坏字节导致两份都无效 */
    mock_reset();
    boot_flash_write(FLASH_META_COPY0_ADDR, (const uint8_t *)"junk", 4U);
    CHECK(boot_meta_load(&out, &copy_idx) == BOOT_META_ERR_NO_VALID);
}

static void test_meta_save_failures(void)
{
    boot_meta_t in;
    boot_meta_t out;
    uint8_t copy_idx = 0U;

    mock_reset();
    make_valid_meta(&in);
    CHECK(boot_meta_save(&in) == BOOT_META_OK);

    /* 擦除失败：旧 copy0 仍有效 */
    mock_fail_erase = 1;
    CHECK(boot_meta_save(&in) == BOOT_META_ERR_FLASH);
    mock_fail_erase = 0;
    CHECK(boot_meta_load(&out, &copy_idx) == BOOT_META_OK);
    CHECK(copy_idx == 0U && out.seq == 1U);

    /* 写失败：copy1 被擦但 copy0 仍有效，回退 copy0 */
    mock_fail_write = 1;
    CHECK(boot_meta_save(&in) == BOOT_META_ERR_FLASH);
    mock_fail_write = 0;
    CHECK(boot_meta_load(&out, &copy_idx) == BOOT_META_OK);
    CHECK(copy_idx == 0U && out.seq == 1U);

    /* 恢复后继续写 copy1，seq=2 */
    CHECK(boot_meta_save(&in) == BOOT_META_OK);
    CHECK(boot_meta_load(&out, &copy_idx) == BOOT_META_OK);
    CHECK(copy_idx == 1U && out.seq == 2U);
}

int main(void)
{
    test_meta_codec();
    test_meta_load_and_save();
    test_meta_save_failures();

    if (failures == 0) {
        printf("W3 HOST TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W3 HOST TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
