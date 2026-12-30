#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "xiaomi_packet.h"

// Single task only. The radio is optional, and is not touched until requested.
#define XIAOMI_RX_SIZE 18

esp_err_t xiaomi_radio_probe(void);
esp_err_t xiaomi_radio_listen(uint8_t channel);
esp_err_t xiaomi_radio_read(uint8_t raw[XIAOMI_RX_SIZE], bool *available);
// Success means local TX completion only. Call listen again to resume reception.
esp_err_t xiaomi_radio_send(const uint8_t packet[XIAOMI_PACKET_SIZE]);
esp_err_t xiaomi_radio_stop(void);
