#pragma once

#include <stdbool.h>
#include <stdint.h>

// Use both functions from one task. Initialization only configures the output.
bool board_led_init(void);

// Logical RGB, 0..255. True means the color was queued or already requested.
bool board_led_set(uint8_t red, uint8_t green, uint8_t blue);
