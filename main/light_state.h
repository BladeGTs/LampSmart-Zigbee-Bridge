#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "command.h"

#define LIGHT_MIN_MIREDS 153
#define LIGHT_MAX_MIREDS 370
#define LIGHT_DEFAULT_MIREDS 250
#define LIGHT_DEFAULT_LEVEL 178
#define LIGHT_EVENING_LEVEL 76
#define LIGHT_EVENING_MIREDS 262
#define LIGHT_EVENING_CHANNEL 32

typedef struct {
    bool on;
    uint8_t level;
    uint16_t mireds;
} light_state_t;

// Output channels are in logical cold/warm order. LampSmart handles any swap.
void light_state_levels(light_state_t state, uint8_t *cold, uint8_t *warm);

// Zero on both channels preserves the settings for the next power-on.
light_state_t light_state_from_channels(uint8_t cold, uint8_t warm, light_state_t previous);

// Presets wake the light. Other actions leave the state unchanged.
light_state_t light_state_preset(light_state_t state, action_t action);
