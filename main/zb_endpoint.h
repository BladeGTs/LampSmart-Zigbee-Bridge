#pragma once

#include "esp_zigbee_core.h"
#include "light_state.h"

#define LAMP_ENDPOINT 1

esp_zb_ep_list_t *lamp_endpoint_create(light_state_t initial);
