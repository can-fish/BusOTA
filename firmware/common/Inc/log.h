//
// Created by ASUS on 2026/11/21.
//

#ifndef BUSOTA_LOG_H
#define BUSOTA_LOG_H
#include <stdint.h>
void log_init(void (*sink)(const uint8_t *buf, uint16_t len));
void log_printf(const char *fmt, ...);

#endif //BUSOTA_LOG_H
