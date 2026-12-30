#pragma once
#include "esp_err.h"
#include "bridge_filter.h"

void bridge_start(light_state_t initial, const light_state_t *bar_initial);
esp_err_t bridge_join(void);
const char *bridge_network(void);
bool bridge_next(bridge_update_t *out);
// Edge for the status LED, independent of attribute change notifications.
bool bridge_take_power_request(void);
bool bridge_set_local(light_state_t state);
// The bar has its own queue. A local update cannot supersede a queued request.
bool bridge_bar_next(light_state_t *out);
bool bridge_bar_set_local(light_state_t state);
// Consume one explicit same-level request for a physical end stop, or zero.
uint8_t bridge_bar_take_limit(void);
// At least one request from the coordinator addressed the bar since boot.
bool bridge_bar_seen(void);
