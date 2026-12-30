#pragma once

#include "esp_zigbee_core.h"
#include "light_state.h"

#define LAMP_ENDPOINT 1
#define BAR_ENDPOINT 2

// Omit the monitor light entirely until a remote has been saved.
esp_zb_ep_list_t *lamp_endpoint_create(light_state_t initial, const light_state_t *bar_initial);
