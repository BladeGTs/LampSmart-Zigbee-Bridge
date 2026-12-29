#pragma once
#include "button.h"

bool controls_init(void);
// Called in the same task as controls_poll(), once per Zigbee update.
void controls_command(void);
void controls_poll(bool allow_ble);
void controls_show(key_action_t stage);
void controls_result(bool success);
bool controls_pressed(void);
