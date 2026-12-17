#include "crc16.h"

#include <stddef.h>

/* CRC-16/CCITT-FALSE：poly=0x1021, init=0xFFFF, refin=false, refout=false, xorout=0
 * 标准校验向量："123456789" -> 0x29B1 */
uint16_t crc16_ccitt_update(uint16_t crc, const uint8_t *data, uint16_t len)
{
    uint16_t i;

    if (data == NULL) {
        return crc;
    }

    for (i = 0U; i < len; i++) {
        uint8_t bit;

        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (bit = 0U; bit < 8U; bit++) {
            if ((crc & 0x8000U) != 0U) {
                crc = (uint16_t)((crc << 1) ^ 0x1021U);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }

    return crc;
}

uint16_t crc16_ccitt(const uint8_t *data, uint16_t len)
{
    if (data == NULL) {
        return CRC16_CCITT_INIT;
    }
    return crc16_ccitt_update(CRC16_CCITT_INIT, data, len);
}
