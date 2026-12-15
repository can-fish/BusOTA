//
// Created by ASUS on 2026/11/21.
//

#ifndef BUSOTA_CAN_FRAME_H
#define BUSOTA_CAN_FRAME_H

#include <stdint.h>

typedef struct {
    uint32_t id;
    uint8_t dlc;
    uint8_t data[8];
} can_frame_t;

#endif //BUSOTA_CAN_FRAME_H
