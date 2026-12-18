#ifndef NODE_B_APP_F103_BSP_OLED_H
#define NODE_B_APP_F103_BSP_OLED_H

#include <stdint.h>

#define BSP_OLED_WIDTH 128U
#define BSP_OLED_HEIGHT 64U
#define BSP_OLED_PAGES (BSP_OLED_HEIGHT / 8U)
#define BSP_OLED_I2C_ADDR (0x3CU << 1)

/* SSD1306 128x64 I2C 初始化：成功返回 0，失败返回 -1（失败不阻塞节点主流程） */
int bsp_oled_init(void);
uint8_t bsp_oled_ready(void);
/* 清空显存并标记 8 个 page 待刷新 */
void bsp_oled_clear(void);
/* 在指定 page（0..7）绘制一行 6x8 字符，自动转大写，最多 21 个字符 */
void bsp_oled_draw_str(uint8_t x, uint8_t page, const char *str);
/* 在指定 page 绘制宽度为 width 的进度条，percent 0..100 */
void bsp_oled_draw_bar(uint8_t x, uint8_t page, uint8_t width, uint8_t percent);
/* 主循环调用：每次最多刷新 1 个脏 page，避免阻塞 OTA ACK */
void bsp_oled_poll(uint32_t now_ms);

#endif /* NODE_B_APP_F103_BSP_OLED_H */
