#ifndef BUSOTA_CRC16_H
#define BUSOTA_CRC16_H

#include <stdint.h>

#define CRC16_CCITT_INIT 0xFFFFU

/* CRC-16/CCITT-FALSE：poly=0x1021, init=0xFFFF, 不反转, xorout=0 */
uint16_t crc16_ccitt(const uint8_t *data, uint16_t len);

/* 增量 CRC：从 crc 继续累加 data[0..len)，首次调用传 CRC16_CCITT_INIT。
 * 用于分段读取 Flash 计算整包 CRC（避免把 24KB 镜像整体搬进 RAM）。 */
uint16_t crc16_ccitt_update(uint16_t crc, const uint8_t *data, uint16_t len);

#endif /* BUSOTA_CRC16_H */
