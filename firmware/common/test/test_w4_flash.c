#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_flash.h"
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

/* 模拟整片 64KB Flash（锁定 0x08000000..0x0800FFFF），验证 app_flash 与 boot_meta 集成 */
static uint8_t mock_flash[64U * 1024U];
static int mock_erase_count;
static int mock_write_count;
static int mock_fail_erase_enabled;
static uint32_t mock_fail_erase_addr;
static int mock_fail_write_enabled;
static uint32_t mock_fail_write_addr;

static int flash_addr_valid(uint32_t addr, uint32_t len)
{
    if (addr < FLASH_BOOT_START || len == 0U ||
        len > ((FLASH_BOOT_START + sizeof(mock_flash)) - addr)) {
        return 0;
    }
    return 1;
}

static int flash_writable_mock(uint32_t addr, uint32_t len)
{
    if (!flash_addr_valid(addr, len)) {
        return 0;
    }
    if (addr >= FLASH_META_START && (addr + len) <= FLASH_META_END) {
        return 1;
    }
    if (addr >= FLASH_APP_A_START && (addr + len) <= FLASH_APP_A_END) {
        return 1;
    }
    if (addr >= FLASH_APP_B_START && (addr + len) <= FLASH_APP_B_END) {
        return 1;
    }
    return 0;
}

int boot_flash_erase_page(uint32_t addr)
{
    if ((addr % FLASH_LAYOUT_PAGE_SIZE) != 0U ||
        !flash_writable_mock(addr, FLASH_LAYOUT_PAGE_SIZE)) {
        return BOOT_FLASH_ERR_PARAM;
    }
    if (mock_fail_erase_enabled && addr == mock_fail_erase_addr) {
        return BOOT_FLASH_ERR_TIMEOUT;
    }
    memset(&mock_flash[addr - FLASH_BOOT_START], 0xFF, FLASH_LAYOUT_PAGE_SIZE);
    mock_erase_count++;
    return BOOT_FLASH_OK;
}

int boot_flash_write(uint32_t addr, const uint8_t *data, uint32_t len)
{
    uint32_t i;

    if (data == NULL || len == 0U || (addr & 1U) != 0U || (len & 1U) != 0U ||
        !flash_writable_mock(addr, len)) {
        return BOOT_FLASH_ERR_PARAM;
    }
    for (i = 0U; i < len; i += 2U) {
        uint32_t half_addr = addr + i;
        if (mock_fail_write_enabled && half_addr == mock_fail_write_addr) {
            return BOOT_FLASH_ERR_TIMEOUT;
        }
        if (mock_flash[half_addr - FLASH_BOOT_START] != 0xFFU ||
            mock_flash[half_addr + 1U - FLASH_BOOT_START] != 0xFFU) {
            return BOOT_FLASH_ERR_PROT;
        }
        mock_flash[half_addr - FLASH_BOOT_START] = data[i];
        mock_flash[half_addr + 1U - FLASH_BOOT_START] = data[i + 1U];
        mock_write_count++;
    }
    return BOOT_FLASH_OK;
}

void boot_flash_read(uint32_t addr, uint8_t *out, uint32_t len)
{
    if (out == NULL || len == 0U) {
        return;
    }
    if (!flash_addr_valid(addr, len)) {
        memset(out, 0xFF, len);
        return;
    }
    memcpy(out, &mock_flash[addr - FLASH_BOOT_START], len);
}

static void mock_reset(void)
{
    memset(mock_flash, 0xFF, sizeof(mock_flash));
    mock_erase_count = 0;
    mock_write_count = 0;
    mock_fail_erase_enabled = 0;
    mock_fail_erase_addr = 0U;
    mock_fail_write_enabled = 0;
    mock_fail_write_addr = 0U;
}

static uint8_t flash_byte(uint32_t addr)
{
    return mock_flash[addr - FLASH_BOOT_START];
}

static void test_app_flash_write_and_page_cross(void)
{
    const uint8_t frame0[6] = {0x10U, 0x11U, 0x12U, 0x13U, 0x14U, 0x15U};
    const uint8_t cross[6] = {0xA0U, 0xA1U, 0xA2U, 0xA3U, 0xA4U, 0xA5U};
    uint32_t i;

    mock_reset();
    CHECK(app_flash_begin_update() == BOOT_FLASH_OK);
    CHECK(app_flash_write_b(0U, frame0, 6U) == BOOT_FLASH_OK);
    CHECK(mock_erase_count == 1);
    for (i = 0U; i < 6U; i++) {
        CHECK(flash_byte(FLASH_APP_B_START + i) == frame0[i]);
    }
    /* 重复写同一帧：幂等跳过，不重复擦写 */
    CHECK(app_flash_write_b(0U, frame0, 6U) == BOOT_FLASH_OK);
    CHECK(mock_erase_count == 1);

    /* offset=1020 长度 6 跨 1024 页边界，应触发两个新页擦除并按半字写入 */
    mock_reset();
    CHECK(app_flash_begin_update() == BOOT_FLASH_OK);
    CHECK(app_flash_write_b(1020U, cross, 6U) == BOOT_FLASH_OK);
    CHECK(mock_erase_count == 2);
    for (i = 0U; i < 6U; i++) {
        CHECK(flash_byte(FLASH_APP_B_START + 1020U + i) == cross[i]);
    }
}

static void test_app_flash_odd_padding_and_retry(void)
{
    const uint8_t odd[5] = {1U, 2U, 3U, 4U, 5U};
    const uint8_t frame[6] = {0x30U, 0x31U, 0x32U, 0x33U, 0x34U, 0x35U};

    /* 奇数长度：最后一字节高字节补 0xFF，CRC 仍按原始 size 计算 */
    mock_reset();
    CHECK(app_flash_begin_update() == BOOT_FLASH_OK);
    CHECK(app_flash_write_b(0U, odd, 5U) == BOOT_FLASH_OK);
    CHECK(flash_byte(FLASH_APP_B_START + 4U) == 5U);
    CHECK(flash_byte(FLASH_APP_B_START + 5U) == 0xFFU);

    /* 写到第 3 个半字失败：重试时前两个半字跳过，仅补写剩余半字 */
    mock_reset();
    CHECK(app_flash_begin_update() == BOOT_FLASH_OK);
    mock_fail_write_enabled = 1;
    mock_fail_write_addr = FLASH_APP_B_START + 4U;
    CHECK(app_flash_write_b(0U, frame, 6U) != BOOT_FLASH_OK);
    CHECK(flash_byte(FLASH_APP_B_START + 0U) == frame[0]);
    CHECK(flash_byte(FLASH_APP_B_START + 3U) == frame[3]);
    CHECK(flash_byte(FLASH_APP_B_START + 4U) == 0xFFU);
    mock_fail_write_enabled = 0;
    CHECK(app_flash_write_b(0U, frame, 6U) == BOOT_FLASH_OK);
    CHECK(mock_erase_count == 1);
    for (uint32_t i = 0U; i < 6U; i++) {
        CHECK(flash_byte(FLASH_APP_B_START + i) == frame[i]);
    }
}

static void test_app_flash_bounds(void)
{
    uint8_t buf[4];
    const uint8_t data[6] = {0};

    mock_reset();
    CHECK(app_flash_begin_update() == BOOT_FLASH_OK);
    CHECK(app_flash_write_b(0U, NULL, 6U) != BOOT_FLASH_OK);
    CHECK(app_flash_write_b(0U, data, 0U) != BOOT_FLASH_OK);
    CHECK(app_flash_write_b(1U, data, 6U) != BOOT_FLASH_OK);
    CHECK(app_flash_write_b(FLASH_APP_B_SIZE, data, 2U) != BOOT_FLASH_OK);
    CHECK(app_flash_write_b(FLASH_APP_B_SIZE - 4U, data, 6U) != BOOT_FLASH_OK);
    CHECK(app_flash_write_b(FLASH_APP_B_SIZE - 2U, data, 2U) == BOOT_FLASH_OK);

    CHECK(app_flash_read_b(0U, buf, 4U) == BOOT_FLASH_OK);
    CHECK(app_flash_read_b(0U, NULL, 4U) != BOOT_FLASH_OK);
    CHECK(app_flash_read_b(0U, buf, 0U) != BOOT_FLASH_OK);
    CHECK(app_flash_read_b(FLASH_APP_B_SIZE, buf, 1U) != BOOT_FLASH_OK);
    CHECK(app_flash_read_b(FLASH_APP_B_SIZE - 2U, buf, 4U) != BOOT_FLASH_OK);
}

static void make_meta(boot_meta_t *meta)
{
    memset(meta, 0, sizeof(*meta));
    meta->seq = 7U;
    meta->boot_target = BOOT_TARGET_A;
    meta->slot_a_state = BOOT_SLOT_STATE_VALID;
    meta->slot_b_state = BOOT_SLOT_STATE_EMPTY;
    meta->slot_a_size = 15992U;
    meta->slot_a_crc16 = 0xF4F8U;
    meta->slot_a_ver_major = 0U;
    meta->slot_a_ver_minor = 2U;
    meta->slot_a_ver_patch = 0U;
}

static void test_app_flash_save_meta(void)
{
    boot_meta_t initial;
    boot_meta_t loaded;

    mock_reset();
    make_meta(&initial);
    CHECK(boot_meta_save(&initial) == BOOT_META_OK);
    CHECK(boot_meta_load(&loaded, NULL) == BOOT_META_OK);
    CHECK(loaded.seq == 1U && loaded.boot_target == BOOT_TARGET_A);

    CHECK(app_flash_save_meta_b(103U, 0x1234U, 0U, 3U, 0U) == BOOT_META_OK);
    CHECK(boot_meta_load(&loaded, NULL) == BOOT_META_OK);
    CHECK(loaded.seq == 2U);
    CHECK(loaded.boot_target == BOOT_TARGET_B);
    CHECK(loaded.slot_b_state == BOOT_SLOT_STATE_TRIAL);
    CHECK(loaded.slot_b_size == 103U);
    CHECK(loaded.slot_b_crc16 == 0x1234U);
    CHECK(loaded.slot_b_ver_major == 0U);
    CHECK(loaded.slot_b_ver_minor == 3U);
    CHECK(loaded.slot_b_ver_patch == 0U);
    CHECK(loaded.copy_progress == 0U);
    CHECK(loaded.trial_boots == 0U);
    CHECK(loaded.swap_stage == BOOT_SWAP_STAGE_IDLE);
    CHECK(loaded.swap_dir == BOOT_SWAP_DIR_NONE);
    /* slot A 旧信息必须保留，供 Bootloader 失败时的状态判断与日志使用 */
    CHECK(loaded.slot_a_state == BOOT_SLOT_STATE_VALID);
    CHECK(loaded.slot_a_size == 15992U);
    CHECK(loaded.slot_a_crc16 == 0xF4F8U);
    CHECK(loaded.slot_a_ver_minor == 2U);

    /* 下一次写另一份副本；模拟擦除失败时旧元数据 target=B 仍有效 */
    mock_fail_erase_enabled = 1;
    mock_fail_erase_addr = FLASH_META_COPY0_ADDR; /* 当前有效 copy1，下一份写 copy0 */
    CHECK(app_flash_save_meta_b(200U, 0x5678U, 0U, 4U, 0U) != BOOT_META_OK);
    CHECK(boot_meta_load(&loaded, NULL) == BOOT_META_OK);
    CHECK(loaded.seq == 2U && loaded.boot_target == BOOT_TARGET_B);
    CHECK(loaded.slot_b_size == 103U);
    mock_fail_erase_enabled = 0;

    /* 无有效元数据时拒绝写 target=B */
    mock_reset();
    CHECK(app_flash_save_meta_b(103U, 0x1234U, 0U, 3U, 0U) != BOOT_META_OK);
}

int main(void)
{
    test_app_flash_write_and_page_cross();
    test_app_flash_odd_padding_and_retry();
    test_app_flash_bounds();
    test_app_flash_save_meta();

    if (failures == 0) {
        printf("W4 FLASH TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W4 FLASH TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
