#pragma once

#include "light_state.h"
#include "nvs.h"

// Main task only. The Zigbee task receives a copy of the initial estimate.
const light_state_t *xiaomi_bridge_init(nvs_handle_t settings);
void xiaomi_bridge_poll(void);
void xiaomi_bridge_command(bar_action_t action);
bool xiaomi_bridge_listening(void);
