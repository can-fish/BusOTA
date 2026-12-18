#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_flash.h"
#include "app_update.h"
#include "boot_flash.h"
#include "boot_meta.h"
#include "boot_update.h"
#include "crc16.h"
#include "flash_layout.h"
#include "ota_proto.h"
#include "version.h"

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

/* 软件级端到端：模拟 64KB 节点 Flash，节点 App 写入 B/元数据 target=B，
 * 再由 Bootloader 搬运 B->A 并切换 target=A，覆盖阶段2+3联合链路。 */
static uint8_t sim_flash[64U * 1024U];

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
    memset(&sim_flash[FLASH_OFF(addr)], 0xFF, FLASH_LAYOUT_PAGE_SIZE);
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
        if (sim_flash[FLASH_OFF(addr + i)] != 0xFFU ||
            sim_flash[FLASH_OFF(addr + i + 1U)] != 0xFFU) {
            return BOOT_FLASH_ERR_PROT;
        }
        sim_flash[FLASH_OFF(addr + i)] = data[i];
        sim_flash[FLASH_OFF(addr + i + 1U)] = data[i + 1U];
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
        image[i] = (uint8_t)((i * 13U + seed) & 0xFFU);
    }
}

/* ---------------- mock 端口 ---------------- */

static int reset_count;
static can_frame_t last_sent;
static int send_count;

static int e2e_flash_check(uint32_t size, uint16_t crc16)
{
    return ota_proto_check_image(&sim_flash[FLASH_OFF(FLASH_APP_B_START)],
                                 size, crc16);
}

static int e2e_send(uint32_t id, const uint8_t *data, uint8_t dlc)
{
    send_count++;
    memset(&last_sent, 0, sizeof(last_sent));
    last_sent.id = id;
    last_sent.dlc = dlc;
    if (data != NULL && dlc <= OTA_PROTO_FRAME_DLC) {
        memcpy(last_sent.data, data, dlc);
    }
    return 0;
}

static void e2e_reset(void)
{
    reset_count++;
}

static const app_update_port_t node_port = {
    app_flash_begin_update,
    app_flash_write_b,
    e2e_flash_check,
    app_flash_save_meta_b,
    e2e_send,
    e2e_reset
};

static void send_ctrl(uint8_t cmd, uint16_t size, uint16_t crc,
                      uint8_t ver_major, uint8_t ver_minor, uint8_t ver_patch,
                      uint32_t now_ms)
{
    ota_proto_ctrl_t ctrl;
    can_frame_t frame;
    uint32_t id;

    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.cmd = cmd;
    ctrl.size = size;
    ctrl.crc16 = crc;
    ctrl.ver_major = ver_major;
    ctrl.ver_minor = ver_minor;
    ctrl.ver_patch = ver_patch;
    CHECK(ota_proto_can_id(BUSOTA_NODE_ID_NODE_A, OTA_PROTO_CAN_TYPE_CTRL, &id) == 0);
    memset(&frame, 0, sizeof(frame));
    frame.id = id;
    frame.dlc = OTA_PROTO_FRAME_DLC;
    CHECK(ota_proto_encode_ctrl(&ctrl, frame.data) == 0);
    app_update_handle_frame(&frame, now_ms);
}

static void send_data(uint16_t seq, const uint8_t *image, uint32_t size, uint32_t now_ms)
{
    ota_proto_data_t data;
    can_frame_t frame;
    uint32_t id;

    CHECK(ota_proto_make_data_frame(seq, image, size, &data) == 0);
    CHECK(ota_proto_can_id(BUSOTA_NODE_ID_NODE_A, OTA_PROTO_CAN_TYPE_DATA, &id) == 0);
    memset(&frame, 0, sizeof(frame));
    frame.id = id;
    frame.dlc = OTA_PROTO_FRAME_DLC;
    CHECK(ota_proto_encode_data(&data, frame.data) == 0);
    app_update_handle_frame(&frame, now_ms);
}

static void check_last_ack(uint8_t type, uint8_t err, uint16_t seq)
{
    ota_proto_ack_t ack;

    CHECK(ota_proto_decode_ack(last_sent.data, last_sent.dlc, &ack) == 0);
    CHECK(ack.type == type && ack.err == err && ack.seq == seq);
}

static void setup_node_flash(const uint8_t *old_image, uint32_t old_size)
{
    boot_meta_t meta;

    memset(sim_flash, 0xFF, sizeof(sim_flash));
    memcpy(&sim_flash[FLASH_OFF(FLASH_APP_A_START)], old_image, old_size);
    memset(&meta, 0, sizeof(meta));
    meta.boot_target = BOOT_TARGET_A;
    meta.slot_a_state = BOOT_SLOT_STATE_VALID;
    meta.slot_a_size = old_size;
    meta.slot_a_crc16 = crc16_ccitt(old_image, (uint16_t)old_size);
    meta.slot_a_ver_major = 0U;
    meta.slot_a_ver_minor = 2U;
    meta.slot_a_ver_patch = 0U;
    meta.slot_b_state = BOOT_SLOT_STATE_EMPTY;
    CHECK(boot_meta_save(&meta) == BOOT_META_OK);
    reset_count = 0;
    send_count = 0;
}

static void test_e2e_success(void)
{
    static uint8_t old_image[512];
    static uint8_t new_image[3000];
    uint16_t new_crc;
    uint16_t seq;
    boot_meta_t meta;
    uint32_t old_seq;
    uint16_t old_crc;

    build_image(old_image, sizeof(old_image), 0x11U);
    old_crc = crc16_ccitt(old_image, (uint16_t)sizeof(old_image));
    build_image(new_image, sizeof(new_image), 0x77U);
    new_crc = crc16_ccitt(new_image, (uint16_t)sizeof(new_image));
    setup_node_flash(old_image, sizeof(old_image));
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    old_seq = meta.seq;

    /* 节点 App 接收新镜像并写入 B */
    app_update_init(&node_port, BUSOTA_NODE_ID_NODE_A, 1000U);
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(new_image), new_crc,
              0U, 3U, 0U, 1000U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    for (seq = 0U; seq < ota_proto_frame_count(sizeof(new_image)); seq++) {
        send_data(seq, new_image, sizeof(new_image), 1001U + seq);
        check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, seq);
    }
    CHECK(memcmp(&sim_flash[FLASH_OFF(FLASH_APP_B_START)], new_image,
                 sizeof(new_image)) == 0);
    CHECK(memcmp(&sim_flash[FLASH_OFF(FLASH_APP_A_START)], old_image,
                 sizeof(old_image)) == 0);

    send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 2000U);
    check_last_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(app_update_state() == APP_UPDATE_READY);
    CHECK(reset_count == 0);
    app_update_poll(2100U);
    CHECK(reset_count == 1);

    /* 重启后 Bootloader 读到 target=B，校验 B 并搬运到 A、切换元数据 */
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(meta.seq == old_seq + 1U);
    CHECK(meta.boot_target == BOOT_TARGET_B);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_TRIAL);
    CHECK(meta.slot_b_size == sizeof(new_image));
    CHECK(meta.slot_b_crc16 == new_crc);
    CHECK(meta.slot_b_ver_minor == 3U);

    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_OK);
    CHECK(memcmp(&sim_flash[FLASH_OFF(FLASH_APP_A_START)], new_image,
                 sizeof(new_image)) == 0);
    CHECK(memcmp(&sim_flash[FLASH_OFF(FLASH_APP_B_START)], old_image,
                 sizeof(old_image)) == 0);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(meta.seq > old_seq);
    CHECK(meta.boot_target == BOOT_TARGET_A);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_TRIAL);
    CHECK(meta.slot_a_size == sizeof(new_image));
    CHECK(meta.slot_a_crc16 == new_crc);
    CHECK(meta.slot_a_ver_minor == 3U);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_VALID);
    CHECK(meta.slot_b_size == sizeof(old_image));
    CHECK(meta.slot_b_crc16 == old_crc);
    CHECK(meta.slot_b_ver_minor == 2U);
    CHECK(meta.copy_progress == 0U);
    CHECK(meta.trial_boots == 0U);

    /* 新 App 启动稳定后确认试运行：A->VALID、B 备份清空 */
    CHECK(app_flash_confirm_a(0U, 3U, 0U) == BOOT_META_OK);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(meta.boot_target == BOOT_TARGET_A);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_VALID);
    CHECK(meta.slot_a_crc16 == new_crc);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_EMPTY);
    CHECK(meta.slot_b_size == 0U);
    CHECK(meta.copy_progress == 0U);
    CHECK(meta.trial_boots == 0U);
    /* 确认后重复调用幂等 */
    CHECK(app_flash_confirm_a(0U, 3U, 0U) == BOOT_META_OK);
}

static void test_e2e_bad_image_keeps_old_a(void)
{
    static uint8_t old_image[512];
    static uint8_t new_image[1500];
    uint16_t new_crc;
    uint16_t seq;
    boot_meta_t meta;

    build_image(old_image, sizeof(old_image), 0x22U);
    build_image(new_image, sizeof(new_image), 0x55U);
    new_crc = crc16_ccitt(new_image, (uint16_t)sizeof(new_image));
    setup_node_flash(old_image, sizeof(old_image));

    /* 传输整包 CRC 错误：节点 END 失败，不写 target=B 元数据，旧 A 不变 */
    app_update_init(&node_port, BUSOTA_NODE_ID_NODE_A, 3000U);
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(new_image),
              (uint16_t)(new_crc ^ 0xFFFFU), 0U, 3U, 0U, 3000U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    for (seq = 0U; seq < ota_proto_frame_count(sizeof(new_image)); seq++) {
        send_data(seq, new_image, sizeof(new_image), 3001U + seq);
    }
    send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 4000U);
    check_last_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_CRC, 0U);
    CHECK(app_update_state() == APP_UPDATE_IDLE);
    CHECK(reset_count == 0);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(meta.boot_target == BOOT_TARGET_A);
    CHECK(meta.slot_a_crc16 == crc16_ccitt(old_image, (uint16_t)sizeof(old_image)));
    CHECK(memcmp(&sim_flash[FLASH_OFF(FLASH_APP_A_START)], old_image,
                 sizeof(old_image)) == 0);

    /* 半途复位/超时同样不改元数据；重新发起正确镜像后仍可成功 */
    app_update_init(&node_port, BUSOTA_NODE_ID_NODE_A, 5000U);
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(new_image), new_crc,
              0U, 3U, 0U, 5000U);
    for (seq = 0U; seq < 5U; seq++) {
        send_data(seq, new_image, sizeof(new_image), 5001U + seq);
    }
    app_update_poll(7005U); /* 最后一帧 now=5005，+2000ms 超时 -> PAUSED 保留会话，旧 A 不变 */
    CHECK(app_update_state() == APP_UPDATE_PAUSED);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(meta.boot_target == BOOT_TARGET_A);
    CHECK(memcmp(&sim_flash[FLASH_OFF(FLASH_APP_A_START)], old_image,
                 sizeof(old_image)) == 0);

    /* 重新开始正确镜像并走完 Bootloader 搬运 */
    app_update_init(&node_port, BUSOTA_NODE_ID_NODE_A, 8000U);
    send_ctrl(OTA_PROTO_CMD_START, (uint16_t)sizeof(new_image), new_crc,
              0U, 3U, 0U, 8000U);
    check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    for (seq = 0U; seq < ota_proto_frame_count(sizeof(new_image)); seq++) {
        send_data(seq, new_image, sizeof(new_image), 8001U + seq);
        check_last_ack(OTA_PROTO_ACK_ACK, (uint8_t)OTA_PROTO_ERR_OK, seq);
    }
    send_ctrl(OTA_PROTO_CMD_END, 0U, 0U, 0U, 0U, 0U, 9000U);
    check_last_ack(OTA_PROTO_ACK_DONE, (uint8_t)OTA_PROTO_ERR_OK, 0U);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(boot_update_install_b(&meta) == BOOT_UPDATE_OK);
    CHECK(memcmp(&sim_flash[FLASH_OFF(FLASH_APP_A_START)], new_image,
                 sizeof(new_image)) == 0);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(meta.boot_target == BOOT_TARGET_A);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_TRIAL);
    CHECK(meta.slot_a_crc16 == new_crc);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_VALID);
    CHECK(app_flash_confirm_a(0U, 3U, 0U) == BOOT_META_OK);
    CHECK(boot_meta_load(&meta, NULL) == BOOT_META_OK);
    CHECK(meta.slot_a_state == BOOT_SLOT_STATE_VALID);
    CHECK(meta.slot_b_state == BOOT_SLOT_STATE_EMPTY);
}

int main(void)
{
    test_e2e_success();
    test_e2e_bad_image_keeps_old_a();

    if (failures == 0) {
        printf("W4 E2E TESTS PASS %d/%d\n", checks, checks);
        return 0;
    }
    printf("W4 E2E TESTS FAIL %d/%d checks failed\n", failures, checks);
    return 1;
}
