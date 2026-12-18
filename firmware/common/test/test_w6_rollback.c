#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_flash.h"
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

#define FLASH_OFF(addr) ((addr) - FLASH_BOOT_START)
#define FLASH_TOTAL_SIZE (64U * 1024U)
#define OLD_IMAGE_SIZE 2500U
#define NEW_IMAGE_SIZE 3000U

/* 模拟整片 64KB Flash（含 Param 尾部 swap scratch 页），支持逐操作断电注入 */
static uint8_t sim_flash[FLASH_TOTAL_SIZE];
static uint8_t init_flash[FLASH_TOTAL_SIZE];
static uint8_t old_slot[FLASH_APP_A_SIZE];
static uint8_t new_slot[FLASH_APP_A_SIZE];

static uint32_t old_crc;
static uint32_t new_crc;

static uint32_t mock_op_count;
static uint32_t mock_cut_at;
static int mock_cut_hit;
static jmp_buf mock_cut_jmp;

static int flash_range_valid(uint32_t addr, uint32_t len)
{
    if (addr < FLASH_BOOT_START || len == 0U ||
        len > ((FLASH_BOOT_START + FLASH_TOTAL_SIZE) - addr)) {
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

static void cut_trigger(void)
{
    mock_cut_hit = 1;
    longjmp(mock_cut_jmp, 1);
}

int boot_flash_erase_page(uint32_t addr)
{
    if ((addr % FLASH_LAYOUT_PAGE_SIZE) != 0U ||
        !flash_writable(addr, FLASH_LAYOUT_PAGE_SIZE)) {
        return BOOT_FLASH_ERR_PARAM;
    }
    mock_op_count++;
    if (mock_cut_at != 0U && mock_op_count == mock_cut_at) {
        cut_trigger();
    }
    memset(&sim_flash[FLASH_OFF(addr)], 0xFF, FLASH_LAYOUT_PAGE_SIZE);
    return BOOT_FLASH_OK;
}

int boot_flash_write(uint32_t addr, const uint8_t *data, uint32_t len)
{
    uint32_t i;
    uint32_t write_len = len;

    if (data == NULL || len == 0U || (addr & 1U) != 0U ||
        (len & 1U) != 0U || !flash_writable(addr, len)) {
        return BOOT_FLASH_ERR_PARAM;
    }
    mock_op_count++;
    if (mock_cut_at != 0U && mock_op_count == mock_cut_at) {
        /* 半页写入后断电，模拟写入中途掉电 */
        write_len = (len / 2U) & ~1U;
    }
    for (i = 0U; i < write_len; i += 2U) {
        if (sim_flash[FLASH_OFF(addr + i)] != 0xFFU ||
            sim_flash[FLASH_OFF(addr + i + 1U)] != 0xFFU) {
            return BOOT_FLASH_ERR_PROT;
        }
        sim_flash[FLASH_OFF(addr + i)] = data[i];
        sim_flash[FLASH_OFF(addr + i + 1U)] = data[i + 1U];
    }
    if (write_len != len) {
        cut_trigger();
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

static void build_image(uint8_t *image, uint32_t len, uint8_t seed)
{
    uint32_t i;

    memset(image, 0, len);
    put_le32(&image[0], 0x20004000UL);
    put_le32(&image[4], 0x08003101UL);
    for (i = 8U; i < len; i++) {
        image[i] = (uint8_t)((i * 17U + seed) & 0xFFU);
    }
}

static void build_slot(uint8_t *slot, uint32_t image_size, uint8_t seed,
                       uint8_t tail)
{
    memset(slot, tail, FLASH_APP_A_SIZE);
    build_image(slot, image_size, seed);
}

static int slot_at(uint32_t base_addr, const uint8_t *slot)
{
    return memcmp(&sim_flash[FLASH_OFF(base_addr)], slot,
                  FLASH_APP_A_SIZE) == 0;
}

static int validate_a(const boot_meta_t *meta)
{
    uint32_t msp;
    uint32_t reset_vec;
    uint16_t crc;

    if (meta->slot_a_state != BOOT_SLOT_STATE_VALID &&
        meta->slot_a_state != BOOT_SLOT_STATE_TRIAL) {
        return 0;
    }
    if (meta->slot_a_size == 0U || meta->slot_a_size > FLASH_APP_A_SIZE) {
        return 0;
    }
    crc = crc16_ccitt(&sim_flash[FLASH_OFF(FLASH_APP_A_START)],
                      (uint16_t)meta->slot_a_size);
    if (crc != meta->slot_a_crc16) {
        return 0;
    }
    msp = *(volatile uint32_t *)&sim_flash[FLASH_OFF(FLASH_APP_A_START)];
    reset_vec = *(volatile uint32_t *)&sim_flash[FLASH_OFF(FLASH_APP_A_START) + 4U];
    if (msp < BOOT_RAM_START || msp > BOOT_RAM_END || (msp & 3U) != 0U) {
        return 0;
    }
    if (reset_vec < FLASH_APP_A_START || reset_vec >= FLASH_APP_A_END ||
        (reset_vec & 1U) == 0U) {
        return 0;
    }
    return 1;
}

/* 与 boot_main_run 相同的启动决策流程（主机版，不跳转） */
#define SIM_STAY 0
#define SIM_JUMP 1

static int sim_boot(boot_meta_t *out)
{
    boot_meta_t m;

    if (boot_meta_load(&m, NULL) != BOOT_META_OK) {
        return SIM_STAY;
    }
    if (m.swap_dir != BOOT_SWAP_DIR_NONE) {
        if (boot_update_resume_swap(&m) != BOOT_UPDATE_OK) {
            return SIM_STAY;
        }
    }
    if (m.boot_target == BOOT_TARGET_B) {
        if (boot_update_install_b(&m) != BOOT_UPDATE_OK) {
            return SIM_STAY;
        }
    }
    if (m.boot_target != BOOT_TARGET_A) {
        return SIM_STAY;
    }
    if (m.slot_a_state == BOOT_SLOT_STATE_TRIAL) {
        if (!validate_a(&m)) {
            if (boot_update_rollback(&m) != BOOT_UPDATE_OK) {
                return SIM_STAY;
            }
        } else if (m.trial_boots >= BOOT_TRIAL_MAX_BOOTS) {
            if (boot_update_rollback(&m) != BOOT_UPDATE_OK) {
                return SIM_STAY;
            }
        } else {
            m.trial_boots++;
            if (boot_meta_save(&m) != BOOT_META_OK) {
                return SIM_STAY;
            }
        }
    }
    if (!validate_a(&m)) {
        return SIM_STAY;
    }
    if (out != NULL) {
        *out = m;
    }
    return SIM_JUMP;
}

static void setup_images(void)
{
    old_crc = 0U;
    new_crc = 0U;
    build_slot(old_slot, OLD_IMAGE_SIZE, 0x11U, 0x5AU);
    build_slot(new_slot, NEW_IMAGE_SIZE, 0x77U, 0xC3U);
    old_crc = crc16_ccitt(old_slot, (uint16_t)OLD_IMAGE_SIZE);
    new_crc = crc16_ccitt(new_slot, (uint16_t)NEW_IMAGE_SIZE);
}

/* 初始状态：A=有效旧镜像(0.2.0)，B=新镜像(0.3.0)，App 已写 target=B / B=TRIAL */
static void setup_install_state(void)
{
    boot_meta_t m;

    memset(sim_flash, 0xFF, sizeof(sim_flash));
    memcpy(&sim_flash[FLASH_OFF(FLASH_APP_A_START)], old_slot,
           FLASH_APP_A_SIZE);
    memcpy(&sim_flash[FLASH_OFF(FLASH_APP_B_START)], new_slot,
           FLASH_APP_A_SIZE);
    memset(&m, 0, sizeof(m));
    m.boot_target = BOOT_TARGET_B;
    m.slot_a_state = BOOT_SLOT_STATE_VALID;
    m.slot_a_size = OLD_IMAGE_SIZE;
    m.slot_a_crc16 = (uint16_t)old_crc;
    m.slot_a_ver_major = 0U;
    m.slot_a_ver_minor = 2U;
    m.slot_a_ver_patch = 0U;
    m.slot_b_state = BOOT_SLOT_STATE_TRIAL;
    m.slot_b_size = NEW_IMAGE_SIZE;
    m.slot_b_crc16 = (uint16_t)new_crc;
    m.slot_b_ver_major = 0U;
    m.slot_b_ver_minor = 3U;
    m.slot_b_ver_patch = 0U;
    CHECK(boot_meta_save(&m) == BOOT_META_OK);
    mock_op_count = 0U;
    mock_cut_at = 0U;
    mock_cut_hit = 0;
}

static void setup_installed_trial_state(void)
{
    boot_meta_t m;

    setup_install_state();
    CHECK(boot_meta_load(&m, NULL) == BOOT_META_OK);
    CHECK(boot_update_install_b(&m) == BOOT_UPDATE_OK);
    mock_op_count = 0U;
    mock_cut_at = 0U;
    mock_cut_hit = 0;
}

static void check_installed_meta(const boot_meta_t *m)
{
    CHECK(m->boot_target == BOOT_TARGET_A);
    CHECK(m->slot_a_state == BOOT_SLOT_STATE_TRIAL);
    CHECK(m->slot_a_size == NEW_IMAGE_SIZE);
    CHECK(m->slot_a_crc16 == (uint16_t)new_crc);
    CHECK(m->slot_a_ver_major == 0U && m->slot_a_ver_minor == 3U &&
          m->slot_a_ver_patch == 0U);
    CHECK(m->slot_b_state == BOOT_SLOT_STATE_VALID);
    CHECK(m->slot_b_size == OLD_IMAGE_SIZE);
    CHECK(m->slot_b_crc16 == (uint16_t)old_crc);
    CHECK(m->slot_b_ver_major == 0U && m->slot_b_ver_minor == 2U &&
          m->slot_b_ver_patch == 0U);
    CHECK(m->swap_stage == BOOT_SWAP_STAGE_IDLE);
    CHECK(m->swap_dir == BOOT_SWAP_DIR_NONE);
    CHECK(m->copy_progress == 0U);
}

static void test_install_swap(void)
{
    boot_meta_t meta;

    setup_install_state();
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_OK);
    CHECK(meta.trial_boots == 0U);
    check_installed_meta(&meta);
    CHECK(slot_at(FLASH_APP_A_START, new_slot));
    CHECK(slot_at(FLASH_APP_B_START, old_slot));

    /* 重新加载确认元数据落盘 */
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    check_installed_meta(&meta);

    /* 参数/状态检查 */
    CHECK(boot_update_install_b(NULL) == BOOT_UPDATE_ERR_PARAM);
    meta.boot_target = BOOT_TARGET_A;
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_ERR_B_STATE);
}

static void test_trial_and_rollback(void)
{
    boot_meta_t meta;
    int i;

    setup_install_state();
    CHECK(sim_boot(&meta) == SIM_JUMP);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_TRIAL);
    CHECK(meta.trial_boots == 1U);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_VALID);
    CHECK(slot_at(FLASH_APP_A_START, new_slot));
    CHECK(slot_at(FLASH_APP_B_START, old_slot));

    CHECK(sim_boot(&meta) == SIM_JUMP);
    CHECK(meta.trial_boots == 2U);
    CHECK(sim_boot(&meta) == SIM_JUMP);
    CHECK(meta.trial_boots == 3U);

    /* 第 4 次启动达到上限：回滚旧版本并跳转 */
    CHECK(sim_boot(&meta) == SIM_JUMP);
    CHECK(meta.boot_target == BOOT_TARGET_A);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_VALID);
    CHECK(meta.slot_a_size == OLD_IMAGE_SIZE);
    CHECK(meta.slot_a_crc16 == (uint16_t)old_crc);
    CHECK(meta.slot_a_ver_minor == 2U);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_EMPTY);
    CHECK(meta.slot_b_size == 0U);
    CHECK(meta.trial_boots == 0U);
    CHECK(meta.swap_dir == BOOT_SWAP_DIR_NONE);
    CHECK(slot_at(FLASH_APP_A_START, old_slot));
    CHECK(slot_at(FLASH_APP_B_START, new_slot));

    /* 回滚后继续正常启动旧版本 */
    for (i = 0; i < 3; i++) {
        CHECK(sim_boot(&meta) == SIM_JUMP);
        CHECK(meta.slot_a_state == BOOT_SLOT_STATE_VALID);
        CHECK(meta.trial_boots == 0U);
        CHECK(slot_at(FLASH_APP_A_START, old_slot));
    }
}

static void test_invalid_trial_and_no_backup(void)
{
    boot_meta_t meta;

    setup_installed_trial_state();
    /* 破坏 A 区镜像内容：试运行校验失败自动回滚 */
    sim_flash[FLASH_OFF(FLASH_APP_A_START) + 100U] ^= 0x01U;
    CHECK(sim_boot(&meta) == SIM_JUMP);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_VALID);
    CHECK(meta.slot_a_crc16 == (uint16_t)old_crc);
    CHECK(meta.slot_a_ver_minor == 2U);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_EMPTY);
    CHECK(slot_at(FLASH_APP_A_START, old_slot));

    /* 没有 B 备份时拒绝回滚且不改元数据 */
    setup_installed_trial_state();
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    meta.slot_b_state = BOOT_SLOT_STATE_EMPTY;
    meta.slot_b_size = 0U;
    meta.slot_b_crc16 = 0U;
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(boot_update_rollback(&meta) == BOOT_UPDATE_ERR_NO_BACKUP);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_TRIAL);

    /* 非 TRIAL 状态拒绝回滚 */
    setup_installed_trial_state();
    CHECK(app_flash_confirm_a(0U, 3U, 0U) == BOOT_META_OK);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(boot_update_rollback(&meta) == BOOT_UPDATE_ERR_TRIAL);
    CHECK(boot_update_rollback(NULL) == BOOT_UPDATE_ERR_PARAM);
}

static void test_confirm_api(void)
{
    boot_meta_t meta;
    int i;

    /* target=B 时确认被拒绝 */
    setup_install_state();
    CHECK(app_flash_confirm_a(0U, 3U, 0U) == BOOT_META_ERR_TARGET);

    /* 试运行期间版本不匹配不确认 */
    setup_installed_trial_state();
    CHECK(app_flash_confirm_a(9U, 9U, 9U) == BOOT_META_ERR_VERSION);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_TRIAL);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_VALID);

    /* 版本匹配确认成功并清理 B 备份元数据 */
    CHECK(app_flash_confirm_a(0U, 3U, 0U) == BOOT_META_OK);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(meta.boot_target == BOOT_TARGET_A);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_VALID);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_EMPTY);
    CHECK(meta.slot_b_size == 0U);
    CHECK(meta.slot_b_crc16 == 0U);
    CHECK(meta.slot_b_ver_major == 0U && meta.slot_b_ver_minor == 0U &&
          meta.slot_b_ver_patch == 0U);
    CHECK(meta.trial_boots == 0U);
    CHECK(meta.swap_stage == BOOT_SWAP_STAGE_IDLE);
    CHECK(meta.swap_dir == BOOT_SWAP_DIR_NONE);
    CHECK(meta.copy_progress == 0U);
    CHECK(app_flash_confirm_a(0U, 3U, 0U) == BOOT_META_OK);

    /* 确认后多次启动不再计数或回滚 */
    for (i = 0; i < 6; i++) {
        CHECK(sim_boot(&meta) == SIM_JUMP);
        CHECK(meta.slot_a_state == BOOT_SLOT_STATE_VALID);
        CHECK(meta.slot_a_ver_minor == 3U);
        CHECK(meta.trial_boots == 0U);
        CHECK(slot_at(FLASH_APP_A_START, new_slot));
    }

    /* 试运行中确认：清计数、保持新版本 */
    setup_install_state();
    CHECK(sim_boot(&meta) == SIM_JUMP);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_TRIAL);
    CHECK(meta.trial_boots == 1U);
    CHECK(app_flash_confirm_a(0U, 3U, 0U) == BOOT_META_OK);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_VALID);
    CHECK(meta.trial_boots == 0U);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_EMPTY);

    /* 空状态拒绝确认 */
    memset(sim_flash, 0xFF, sizeof(sim_flash));
    memset(&meta, 0, sizeof(meta));
    meta.boot_target = BOOT_TARGET_A;
    meta.slot_a_state = BOOT_SLOT_STATE_EMPTY;
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);
    CHECK(app_flash_confirm_a(0U, 2U, 0U) == BOOT_META_ERR_STATE);
}

static void test_powerloss_install(void)
{
    boot_meta_t meta;
    uint32_t total_ops;
    volatile uint32_t cut;

    setup_install_state();
    memcpy(init_flash, sim_flash, sizeof(init_flash));
    mock_op_count = 0U;
    mock_cut_at = 0U;
    mock_cut_hit = 0;
    CHECK(sim_boot(&meta) == SIM_JUMP);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_TRIAL);
    CHECK(meta.trial_boots == 1U);
    total_ops = mock_op_count;
    CHECK(total_ops > 200U);

    for (cut = 1U; cut <= total_ops; cut++) {
        memcpy(sim_flash, init_flash, sizeof(sim_flash));
        mock_op_count = 0U;
        mock_cut_at = cut;
        mock_cut_hit = 0;
        if (setjmp(mock_cut_jmp) == 0) {
            boot_meta_t tmp;
            (void)sim_boot(&tmp);
        }
        CHECK(mock_cut_hit == 1);
        mock_cut_at = 0U;
        mock_cut_hit = 0;

        /* 复电启动：必须自动续完安装并进入试运行 */
        CHECK(sim_boot(&meta) == SIM_JUMP);
        check_installed_meta(&meta);
        CHECK(meta.slot_a_state == BOOT_SLOT_STATE_TRIAL);
        CHECK(meta.trial_boots == 1U);
        CHECK(slot_at(FLASH_APP_A_START, new_slot));
        CHECK(slot_at(FLASH_APP_B_START, old_slot));
    }
}

static void test_powerloss_rollback(void)
{
    boot_meta_t meta;
    uint32_t total_ops;
    volatile uint32_t cut;

    setup_installed_trial_state();
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    meta.trial_boots = BOOT_TRIAL_MAX_BOOTS;
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);
    memcpy(init_flash, sim_flash, sizeof(init_flash));

    mock_op_count = 0U;
    mock_cut_at = 0U;
    mock_cut_hit = 0;
    CHECK(sim_boot(&meta) == SIM_JUMP);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_VALID);
    CHECK(meta.slot_a_ver_minor == 2U);
    CHECK(slot_at(FLASH_APP_A_START, old_slot));
    total_ops = mock_op_count;
    CHECK(total_ops > 200U);

    for (cut = 1U; cut <= total_ops; cut++) {
        memcpy(sim_flash, init_flash, sizeof(sim_flash));
        mock_op_count = 0U;
        mock_cut_at = cut;
        mock_cut_hit = 0;
        if (setjmp(mock_cut_jmp) == 0) {
            boot_meta_t tmp;
            (void)sim_boot(&tmp);
        }
        CHECK(mock_cut_hit == 1);
        mock_cut_at = 0U;
        mock_cut_hit = 0;

        CHECK(sim_boot(&meta) == SIM_JUMP);
        CHECK(meta.boot_target == BOOT_TARGET_A);
        CHECK(meta.slot_a_state == BOOT_SLOT_STATE_VALID);
        CHECK(meta.slot_a_size == OLD_IMAGE_SIZE);
        CHECK(meta.slot_a_crc16 == (uint16_t)old_crc);
        CHECK(meta.slot_a_ver_minor == 2U);
        CHECK(meta.slot_b_state == BOOT_SLOT_STATE_EMPTY);
        CHECK(meta.slot_b_size == 0U);
        CHECK(meta.trial_boots == 0U);
        CHECK(meta.swap_dir == BOOT_SWAP_DIR_NONE);
        CHECK(meta.swap_stage == BOOT_SWAP_STAGE_IDLE);
        CHECK(meta.copy_progress == 0U);
        CHECK(slot_at(FLASH_APP_A_START, old_slot));
        CHECK(slot_at(FLASH_APP_B_START, new_slot));
    }
}

int main(void)
{
    setup_images();
    test_install_swap();
    test_trial_and_rollback();
    test_invalid_trial_and_no_backup();
    test_confirm_api();
    test_powerloss_install();
    test_powerloss_rollback();

    if (failures == 0) {
        printf("W6 ROLLBACK TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W6 ROLLBACK TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
