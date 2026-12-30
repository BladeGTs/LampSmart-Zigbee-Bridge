#pragma once

#include "command.h"
#include "nvs.h"

// Run only on the main task. Learning never pairs the lamp or transmits.
bool xiaomi_session_command(nvs_handle_t settings, bar_action_t action);
bool xiaomi_session_send(nvs_handle_t settings, bar_action_t action, unsigned steps);
bool xiaomi_session_remote(nvs_handle_t settings, uint32_t *id);
void xiaomi_session_poll(void);
bool xiaomi_session_active(void);
