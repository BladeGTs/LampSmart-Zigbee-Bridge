#pragma once
#include "esp_err.h"
#include "bridge_filter.h"

void bridge_start(light_state_t initial);
esp_err_t bridge_join(void);
const char *bridge_network(void);
bool bridge_next(bridge_update_t *out);
// Edge for the status LED, independent of attribute change notifications.
bool bridge_take_power_request(void);
bool bridge_set_local(light_state_t state);
