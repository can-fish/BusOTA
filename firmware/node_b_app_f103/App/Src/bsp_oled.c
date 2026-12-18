#include "bsp_oled.h"

#include "i2c.h"

#include <string.h>

#define OLED_CTRL_CMD 0x00U
#define OLED_CTRL_DATA 0x40U
#define OLED_I2C_TIMEOUT_MS 5U
#define OLED_RETRY_BACKOFF_MS 100U

typedef struct {
    char ch;
    uint8_t cols[5];
} oled_glyph_t;

static const oled_glyph_t glyphs[] = {
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00}},
    {'-', {0x08, 0x08, 0x08, 0x08, 0x08}},
    {'.', {0x00, 0x60, 0x60, 0x00, 0x00}},
    {':', {0x00, 0x36, 0x36, 0x00, 0x00}},
    {'%', {0x23, 0x13, 0x08, 0x64, 0x62}},
    {'/', {0x20, 0x10, 0x08, 0x04, 0x02}},
    {'!', {0x00, 0x00, 0x5F, 0x00, 0x00}},
    {'?', {0x02, 0x01, 0x51, 0x09, 0x06}},
    {'>', {0x41, 0x22, 0x14, 0x08, 0x00}},
    {'+', {0x08, 0x08, 0x3E, 0x08, 0x08}},
    {'=', {0x14, 0x14, 0x14, 0x14, 0x14}},
    {'_', {0x40, 0x40, 0x40, 0x40, 0x40}},
    {'0', {0x3E, 0x51, 0x49, 0x45, 0x3E}},
    {'1', {0x00, 0x42, 0x7F, 0x40, 0x00}},
    {'2', {0x42, 0x61, 0x51, 0x49, 0x46}},
    {'3', {0x21, 0x41, 0x45, 0x4B, 0x31}},
    {'4', {0x18, 0x14, 0x12, 0x7F, 0x10}},
    {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
    {'6', {0x3C, 0x4A, 0x49, 0x49, 0x30}},
    {'7', {0x01, 0x71, 0x09, 0x05, 0x03}},
    {'8', {0x36, 0x49, 0x49, 0x49, 0x36}},
    {'9', {0x06, 0x49, 0x49, 0x29, 0x1E}},
    {'A', {0x7E, 0x11, 0x11, 0x11, 0x7E}},
    {'B', {0x7F, 0x49, 0x49, 0x49, 0x36}},
    {'C', {0x3E, 0x41, 0x41, 0x41, 0x22}},
    {'D', {0x7F, 0x41, 0x41, 0x22, 0x1C}},
    {'E', {0x7F, 0x49, 0x49, 0x49, 0x41}},
    {'F', {0x7F, 0x09, 0x09, 0x09, 0x01}},
    {'G', {0x3E, 0x41, 0x49, 0x49, 0x7A}},
    {'H', {0x7F, 0x08, 0x08, 0x08, 0x7F}},
    {'I', {0x00, 0x41, 0x7F, 0x41, 0x00}},
    {'J', {0x20, 0x40, 0x41, 0x3F, 0x01}},
    {'K', {0x7F, 0x08, 0x14, 0x22, 0x41}},
    {'L', {0x7F, 0x40, 0x40, 0x40, 0x40}},
    {'M', {0x7F, 0x02, 0x0C, 0x02, 0x7F}},
    {'N', {0x7F, 0x04, 0x08, 0x10, 0x7F}},
    {'O', {0x3E, 0x41, 0x41, 0x41, 0x3E}},
    {'P', {0x7F, 0x09, 0x09, 0x09, 0x06}},
    {'Q', {0x3E, 0x41, 0x51, 0x21, 0x5E}},
    {'R', {0x7F, 0x09, 0x19, 0x29, 0x46}},
    {'S', {0x46, 0x49, 0x49, 0x49, 0x31}},
    {'T', {0x01, 0x01, 0x7F, 0x01, 0x01}},
    {'U', {0x3F, 0x40, 0x40, 0x40, 0x3F}},
    {'V', {0x1F, 0x20, 0x40, 0x20, 0x1F}},
    {'W', {0x3F, 0x40, 0x38, 0x40, 0x3F}},
    {'X', {0x63, 0x14, 0x08, 0x14, 0x63}},
    {'Y', {0x07, 0x08, 0x70, 0x08, 0x07}},
    {'Z', {0x61, 0x51, 0x49, 0x45, 0x43}},
};

static uint8_t framebuf[BSP_OLED_PAGES][BSP_OLED_WIDTH];
static uint8_t dirty_mask;
static uint8_t ready;
static uint8_t tx_buf[1U + BSP_OLED_WIDTH];
static uint32_t retry_at_ms;

static int oled_cmds(const uint8_t *cmds, uint8_t len)
{
    uint8_t buf[32];

    if (ready == 0U || cmds == NULL || len == 0U || len > 31U) {
        return -1;
    }
    buf[0] = OLED_CTRL_CMD;
    memcpy(&buf[1], cmds, len);
    return HAL_I2C_Master_Transmit(&hi2c1, BSP_OLED_I2C_ADDR, buf,
                                   (uint16_t)(len + 1U),
                                   OLED_I2C_TIMEOUT_MS) == HAL_OK ? 0 : -1;
}

static const uint8_t *glyph_for(char c)
{
    uint32_t i;

    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    for (i = 0U; i < sizeof(glyphs) / sizeof(glyphs[0]); i++) {
        if (glyphs[i].ch == c) {
            return glyphs[i].cols;
        }
    }
    return glyphs[7].cols; /* '?' */
}

int bsp_oled_init(void)
{
    static const uint8_t init_cmds[] = {
        0xAE,       /* display off */
        0xD5, 0x80, /* clock divide */
        0xA8, 0x3F, /* multiplex 1/64 */
        0xD3, 0x00, /* display offset */
        0x40,       /* start line 0 */
        0x8D, 0x14, /* charge pump on */
        0x20, 0x00, /* horizontal addressing */
        0xA1,       /* segment remap */
        0xC8,       /* COM scan dec */
        0xDA, 0x12, /* COM pins */
        0x81, 0xCF, /* contrast */
        0xD9, 0xF1, /* precharge */
        0xDB, 0x40, /* VCOMH */
        0xA4,       /* resume RAM display */
        0xA6,       /* normal display */
        0x2E,       /* deactivate scroll */
        0xAF        /* display on */
    };
    uint8_t page;

    ready = 1U;
    ready = (HAL_I2C_IsDeviceReady(&hi2c1, BSP_OLED_I2C_ADDR, 2U,
                                   OLED_I2C_TIMEOUT_MS) == HAL_OK) ? 1U : 0U;
    if (ready == 0U) {
        return -1;
    }
    if (oled_cmds(init_cmds, (uint8_t)sizeof(init_cmds)) != 0) {
        ready = 0U;
        return -1;
    }
    for (page = 0U; page < BSP_OLED_PAGES; page++) {
        uint8_t addr_cmds[3] = {
            (uint8_t)(0xB0U | page), 0x00U, 0x10U
        };
        if (oled_cmds(addr_cmds, (uint8_t)sizeof(addr_cmds)) != 0) {
            ready = 0U;
            return -1;
        }
    }
    memset(framebuf, 0, sizeof(framebuf));
    dirty_mask = 0xFFU;
    retry_at_ms = 0U;
    return 0;
}

uint8_t bsp_oled_ready(void)
{
    return ready;
}

void bsp_oled_clear(void)
{
    memset(framebuf, 0, sizeof(framebuf));
    dirty_mask = 0xFFU;
}

void bsp_oled_draw_str(uint8_t x, uint8_t page, const char *str)
{
    if (page >= BSP_OLED_PAGES || str == NULL) {
        return;
    }
    while (*str != '\0' && (uint8_t)(x + 5U) <= BSP_OLED_WIDTH) {
        const uint8_t *cols = glyph_for(*str);
        uint8_t i;

        for (i = 0U; i < 5U; i++) {
            framebuf[page][x + i] = cols[i];
        }
        if ((uint8_t)(x + 5U) < BSP_OLED_WIDTH) {
            framebuf[page][x + 5U] = 0U;
        }
        x = (uint8_t)(x + 6U);
        str++;
    }
    dirty_mask |= (uint8_t)(1U << page);
}

void bsp_oled_draw_bar(uint8_t x, uint8_t page, uint8_t width, uint8_t percent)
{
    uint8_t i;

    if (page >= BSP_OLED_PAGES || width == 0U ||
        (uint16_t)x + (uint16_t)width > BSP_OLED_WIDTH) {
        return;
    }
    if (percent > 100U) {
        percent = 100U;
    }
    for (i = 0U; i < width; i++) {
        if (((uint16_t)i * 100U) / width < percent) {
            framebuf[page][x + i] = 0x7EU;
        } else {
            framebuf[page][x + i] = 0x00U;
        }
    }
    dirty_mask |= (uint8_t)(1U << page);
}

void bsp_oled_poll(uint32_t now_ms)
{
    uint8_t page;
    uint8_t addr_cmds[3];

    if (ready == 0U || dirty_mask == 0U) {
        return;
    }
    if ((int32_t)(now_ms - retry_at_ms) < 0) {
        return;
    }

    for (page = 0U; page < BSP_OLED_PAGES; page++) {
        if ((dirty_mask & (uint8_t)(1U << page)) != 0U) {
            break;
        }
    }
    if (page >= BSP_OLED_PAGES) {
        return;
    }

    addr_cmds[0] = (uint8_t)(0xB0U | page);
    addr_cmds[1] = 0x00U;
    addr_cmds[2] = 0x10U;
    if (oled_cmds(addr_cmds, (uint8_t)sizeof(addr_cmds)) != 0) {
        retry_at_ms = now_ms + OLED_RETRY_BACKOFF_MS;
        return;
    }

    tx_buf[0] = OLED_CTRL_DATA;
    memcpy(&tx_buf[1], framebuf[page], BSP_OLED_WIDTH);
    if (HAL_I2C_Master_Transmit(&hi2c1, BSP_OLED_I2C_ADDR, tx_buf,
                                (uint16_t)sizeof(tx_buf),
                                OLED_I2C_TIMEOUT_MS) == HAL_OK) {
        dirty_mask &= (uint8_t)~(1U << page);
    } else {
        retry_at_ms = now_ms + OLED_RETRY_BACKOFF_MS;
    }
}
