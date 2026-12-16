#ifndef BUSOTA_CRC16_H
#define BUSOTA_CRC16_H

#include <stdint.h>

#define CRC16_CCITT_INIT 0xFFFFU

/* CRC-16/CCITT-FALSE：poly=0x1021, init=0xFFFF, 不反转, xorout=0 */
uint16_t crc16_ccitt(const uint8_t *data, uint16_t len);

#endif /* BUSOTA_CRC16_H */
