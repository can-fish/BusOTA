#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "boot_flash.h"
#include "boot_meta.h"
#include "boot_update.h"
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

/* 模拟整片 64KB Flash（0x08000000..0x0800FFFF），用于 Bootloader 搬运逻辑集成测试 */
static uint8_t sim_flash[64U * 1024U];
static int mock_fail_erase_enabled;
static uint32_t mock_fail_erase_addr;
static int mock_fail_erase_meta;
static int mock_fail_write_enabled;
static uint32_t mock_fail_write_addr;
static int mock_erase_count;

#define FLASH_OFF(addr) ((addr) - FLASH_BOOT_START)

static int flash_range_valid(uint32_t addr, uint32_t len)
{
    if (addr < FLASH_BOOT_START || len == 0U ||
        len > ((FLASH_BOOT_START + sizeof(sim_flash)) - addr)) {
        return 0;
    }
    return 1;
}

static int flash_writable(uint32_t addr, uint32_t len)
{
    if (!flash_range_valid(addr, len)) {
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
    if (addr >= FLASH_SWAP_SCRATCH_ADDR &&
        (addr + len) <= (FLASH_SWAP_SCRATCH_ADDR + FLASH_SWAP_SCRATCH_SIZE)) {
        return 1;
    }
    return 0;
}

int boot_flash_erase_page(uint32_t addr)
{
    if ((addr % FLASH_LAYOUT_PAGE_SIZE) != 0U ||
        !flash_writable(addr, FLASH_LAYOUT_PAGE_SIZE)) {
        return BOOT_FLASH_ERR_PARAM;
    }
    if (mock_fail_erase_meta &&
        addr >= FLASH_META_START && addr < FLASH_META_END) {
        return BOOT_FLASH_ERR_TIMEOUT;
    }
    if (mock_fail_erase_enabled && addr == mock_fail_erase_addr) {
        return BOOT_FLASH_ERR_TIMEOUT;
    }
    memset(&sim_flash[FLASH_OFF(addr)], 0xFF, FLASH_LAYOUT_PAGE_SIZE);
    mock_erase_count++;
    return BOOT_FLASH_OK;
}

int boot_flash_write(uint32_t addr, const uint8_t *data, uint32_t len)
{
    uint32_t i;

    if (data == NULL || len == 0U || (addr & 1U) != 0U || (len & 1U) != 0U ||
        !flash_writable(addr, len)) {
        return BOOT_FLASH_ERR_PARAM;
    }
    for (i = 0U; i < len; i += 2U) {
        uint32_t half_addr = addr + i;
        if (mock_fail_write_enabled && half_addr == mock_fail_write_addr) {
            return BOOT_FLASH_ERR_TIMEOUT;
        }
        if (sim_flash[FLASH_OFF(half_addr)] != 0xFFU ||
            sim_flash[FLASH_OFF(half_addr + 1U)] != 0xFFU) {
            return BOOT_FLASH_ERR_PROT;
        }
        sim_flash[FLASH_OFF(half_addr)] = data[i];
        sim_flash[FLASH_OFF(half_addr + 1U)] = data[i + 1U];
    }
    return BOOT_FLASH_OK;
}

void boot_flash_read(uint32_t addr, uint8_t *out, uint32_t len)
{
    if (out == NULL || len == 0U) {
        return;
    }
    if (!flash_range_valid(addr, len)) {
        memset(out, 0xFF, len);
        return;
    }
    memcpy(out, &sim_flash[FLASH_OFF(addr)], len);
}

static void put_le32(uint8_t *buf, uint32_t value)
{
    buf[0] = (uint8_t)(value & 0xFFU);
    buf[1] = (uint8_t)((value >> 8) & 0xFFU);
    buf[2] = (uint8_t)((value >> 16) & 0xFFU);
    buf[3] = (uint8_t)((value >> 24) & 0xFFU);
}

static void build_image(uint8_t *image, uint32_t len)
{
    uint32_t i;

    memset(image, 0, len);
    put_le32(&image[0], 0x20004000UL);
    put_le32(&image[4], 0x08003101UL);
    for (i = 8U; i < len; i++) {
        image[i] = (uint8_t)((i * 29U + 5U) & 0xFFU);
    }
}

static void mock_reset(void)
{
    memset(sim_flash, 0xFF, sizeof(sim_flash));
    /* A 区预填 0xAA，便于确认搬运前失败不会破坏 A 区/搬运会擦除覆盖 */
    memset(&sim_flash[FLASH_OFF(FLASH_APP_A_START)], 0xAA, FLASH_APP_A_SIZE);
    mock_fail_erase_enabled = 0;
    mock_fail_erase_addr = 0U;
    mock_fail_erase_meta = 0;
    mock_fail_write_enabled = 0;
    mock_fail_write_addr = 0U;
    mock_erase_count = 0;
}

static void setup_target_b(const uint8_t *image, uint32_t size, uint16_t crc,
                           boot_meta_t *meta)
{
    mock_reset();
    memcpy(&sim_flash[FLASH_OFF(FLASH_APP_B_START)], image, size);
    memset(meta, 0, sizeof(*meta));
    meta->boot_target = BOOT_TARGET_B;
    meta->slot_a_state = BOOT_SLOT_STATE_VALID;
    meta->slot_a_size = 15992U;
    meta->slot_a_crc16 = 0xA1B2U;
    meta->slot_a_ver_major = 0U;
    meta->slot_a_ver_minor = 2U;
    meta->slot_a_ver_patch = 0U;
    meta->slot_b_state = BOOT_SLOT_STATE_VALID;
    meta->slot_b_size = size;
    meta->slot_b_crc16 = crc;
    meta->slot_b_ver_major = 0U;
    meta->slot_b_ver_minor = 3U;
    meta->slot_b_ver_patch = 0U;
    meta->copy_progress = 0U;
}

static int a_matches(const uint8_t *image, uint32_t size)
{
    return memcmp(&sim_flash[FLASH_OFF(FLASH_APP_A_START)], image, size) == 0;
}

static int b_matches(const uint8_t *image, uint32_t size)
{
    return memcmp(&sim_flash[FLASH_OFF(FLASH_APP_B_START)], image, size) == 0;
}

static void check_meta_still_target_b(uint16_t expect_size, uint16_t expect_crc)
{
    boot_meta_t loaded;

    CHECK(boot_meta_load(&loaded, NULL) == BOOT_META_OK);
    CHECK(loaded.seq == 1U);
    CHECK(loaded.boot_target == BOOT_TARGET_B);
    CHECK(loaded.slot_a_state == BOOT_SLOT_STATE_VALID);
    CHECK(loaded.slot_a_size == 15992U);
    CHECK(loaded.slot_b_state == BOOT_SLOT_STATE_VALID);
    CHECK(loaded.slot_b_size == expect_size);
    CHECK(loaded.slot_b_crc16 == expect_crc);
}

static void check_meta_switched_to_a(uint32_t size, uint16_t crc)
{
    boot_meta_t loaded;

    CHECK(boot_meta_load(&loaded, NULL) == BOOT_META_OK);
    CHECK(loaded.seq == 2U);
    CHECK(loaded.boot_target == BOOT_TARGET_A);
    CHECK(loaded.slot_a_state == BOOT_SLOT_STATE_VALID);
    CHECK(loaded.slot_a_size == size);
    CHECK(loaded.slot_a_crc16 == crc);
    CHECK(loaded.slot_a_ver_major == 0U);
    CHECK(loaded.slot_a_ver_minor == 3U);
    CHECK(loaded.slot_a_ver_patch == 0U);
    CHECK(loaded.slot_b_state == BOOT_SLOT_STATE_EMPTY);
    CHECK(loaded.slot_b_size == 0U);
    CHECK(loaded.slot_b_crc16 == 0U);
    CHECK(loaded.slot_b_ver_major == 0U);
    CHECK(loaded.slot_b_ver_minor == 0U);
    CHECK(loaded.slot_b_ver_patch == 0U);
    CHECK(loaded.copy_progress == 0U);
}

static void test_install_b_ok(void)
{
    static uint8_t image[3000];
    boot_meta_t meta;
    uint16_t crc;

    /* 3000B 跨 3 页 */
    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    setup_target_b(image, sizeof(image), crc, &meta);
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_OK);
    CHECK(a_matches(image, sizeof(image)));
    CHECK(b_matches(image, sizeof(image)));
    CHECK(sim_flash[FLASH_OFF(FLASH_APP_A_START) + 2999U] == image[2999]);
    /* 第 3 页剩余部分为 0xFF（搬运按页擦除） */
    CHECK(sim_flash[FLASH_OFF(FLASH_APP_A_START) + 3000U] == 0xFFU);
    check_meta_switched_to_a(sizeof(image), crc);
}

static void test_install_b_odd_size(void)
{
    static uint8_t image[1025];
    boot_meta_t meta;
    uint16_t crc;

    /* 跨页且奇数长度：末页写入 1 字节 + 0xFF 补齐 */
    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    setup_target_b(image, sizeof(image), crc, &meta);
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_OK);
    CHECK(a_matches(image, sizeof(image)));
    CHECK(sim_flash[FLASH_OFF(FLASH_APP_A_START) + 1024U] == image[1024]);
    CHECK(sim_flash[FLASH_OFF(FLASH_APP_A_START) + 1025U] == 0xFFU);
    CHECK(sim_flash[FLASH_OFF(FLASH_APP_A_START) + 1026U] == 0xFFU);
    check_meta_switched_to_a(sizeof(image), crc);
}

static void test_install_b_validation_fail(void)
{
    static uint8_t image[2000];
    boot_meta_t meta;
    uint16_t crc;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));

    /* B CRC 错：A 保持旧内容 0xAA，元数据不变 */
    setup_target_b(image, sizeof(image), (uint16_t)(crc ^ 0xFFFFU), &meta);
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_ERR_B_CRC);
    CHECK(sim_flash[FLASH_OFF(FLASH_APP_A_START)] == 0xAAU);
    check_meta_still_target_b(sizeof(image), (uint16_t)(crc ^ 0xFFFFU));

    /* B 向量表非法（CRC 按坏向量镜像计算） */
    build_image(image, sizeof(image));
    put_le32(&image[4], 0x08003100UL);
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    setup_target_b(image, sizeof(image), crc, &meta);
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_ERR_B_VECTOR);
    CHECK(sim_flash[FLASH_OFF(FLASH_APP_A_START)] == 0xAAU);
    check_meta_still_target_b(sizeof(image), crc);

    /* 状态/大小/空指针参数校验 */
    setup_target_b(image, sizeof(image), crc, &meta);
    meta.slot_b_state = BOOT_SLOT_STATE_EMPTY;
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_ERR_B_STATE);
    meta.slot_b_state = BOOT_SLOT_STATE_VALID;
    meta.slot_b_size = 0U;
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_ERR_B_SIZE);
    meta.slot_b_size = FLASH_APP_B_SIZE + 1U;
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_ERR_B_SIZE);
    CHECK(boot_update_install_b(NULL) == BOOT_UPDATE_ERR_PARAM);
}

static void test_install_b_erase_fail_retry(void)
{
    static uint8_t image[3000];
    boot_meta_t meta;
    uint16_t crc;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    setup_target_b(image, sizeof(image), crc, &meta);
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);

    /* 第 2 页擦除失败：第 1 页可能已改，但元数据仍 target=B，B 未改动 */
    mock_fail_erase_enabled = 1;
    mock_fail_erase_addr = FLASH_APP_A_START + FLASH_LAYOUT_PAGE_SIZE;
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_ERR_ERASE);
    CHECK(b_matches(image, sizeof(image)));
    check_meta_still_target_b(sizeof(image), crc);

    /* 清除故障后重入，从头重拷并成功 */
    mock_fail_erase_enabled = 0;
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_OK);
    CHECK(a_matches(image, sizeof(image)));
    check_meta_switched_to_a(sizeof(image), crc);
}

static void test_install_b_write_fail_retry(void)
{
    static uint8_t image[3000];
    boot_meta_t meta;
    uint16_t crc;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    setup_target_b(image, sizeof(image), crc, &meta);
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);

    mock_fail_write_enabled = 1;
    mock_fail_write_addr = FLASH_APP_A_START + 2U * FLASH_LAYOUT_PAGE_SIZE;
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_ERR_WRITE);
    check_meta_still_target_b(sizeof(image), crc);

    mock_fail_write_enabled = 0;
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_OK);
    CHECK(a_matches(image, sizeof(image)));
    check_meta_switched_to_a(sizeof(image), crc);
}

static void test_install_b_meta_fail_retry(void)
{
    static uint8_t image[3000];
    boot_meta_t meta;
    uint16_t crc;

    build_image(image, sizeof(image));
    crc = crc16_ccitt(image, (uint16_t)sizeof(image));
    setup_target_b(image, sizeof(image), crc, &meta);
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);

    /* 元数据写入失败：A 已通过校验但旧元数据仍 target=B，重启可再次搬运 */
    mock_fail_erase_meta = 1;
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_ERR_META);
    CHECK(a_matches(image, sizeof(image)));
    check_meta_still_target_b(sizeof(image), crc);

    mock_fail_erase_meta = 0;
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_OK);
    CHECK(a_matches(image, sizeof(image)));
    check_meta_switched_to_a(sizeof(image), crc);
}

static void test_reason_strings(void)
{
    CHECK(strcmp(boot_update_reason(BOOT_UPDATE_OK), "ok") == 0);
    CHECK(boot_update_reason(BOOT_UPDATE_ERR_B_CRC) != NULL);
    CHECK(boot_update_reason(BOOT_UPDATE_ERR_ERASE) != NULL);
    CHECK(boot_update_reason(BOOT_UPDATE_ERR_META) != NULL);
    CHECK(boot_update_reason(-999) != NULL);
}

int main(void)
{
    test_install_b_ok();
    test_install_b_odd_size();
    test_install_b_validation_fail();
    test_install_b_erase_fail_retry();
    test_install_b_write_fail_retry();
    test_install_b_meta_fail_retry();
    test_reason_strings();

    if (failures == 0) {
        printf("W4 BOOT TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W4 BOOT TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
