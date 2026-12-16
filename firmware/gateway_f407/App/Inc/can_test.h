#ifndef GATEWAY_F407_CAN_TEST_H
#define GATEWAY_F407_CAN_TEST_H

#include <stdint.h>

int can_test_loopback(uint32_t frames);
int can_test_link(uint32_t self_id, uint32_t peer_id);

#endif //GATEWAY_F407_CAN_TEST_H
