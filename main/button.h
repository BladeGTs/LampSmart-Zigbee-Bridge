#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    KEY_NONE, KEY_TAP, KEY_LAMP, KEY_REMOTE, KEY_ZIGBEE, KEY_CANCEL
} key_action_t;

// Start with a zeroed instance each time the purpose of the button changes.
typedef struct {
    bool started, raw, down, armed;
    int64_t changed_ms, pressed_ms;
    key_action_t preview;
} button_t;

// Only a debounced release returns an action. preview is for the indicator only.
key_action_t button_sample(button_t *key, bool pressed, int64_t now_ms);
