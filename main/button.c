#include "button.h"

static key_action_t classify(int64_t ms)
{
    if (ms >= 20000) return KEY_CANCEL;
    if (ms >= 15000) return KEY_ZIGBEE;
    if (ms >= 10000) return KEY_REMOTE;
    if (ms >= 5000) return KEY_LAMP;
    if (ms >= 100 && ms <= 1500) return KEY_TAP;
    return KEY_NONE;
}

key_action_t button_sample(button_t *key, bool pressed, int64_t now_ms)
{
    if (!key->started || pressed != key->raw) {
        key->started = true;
        key->raw = pressed;
        key->changed_ms = now_ms;
    }
    const int64_t stable_ms = now_ms - key->changed_ms;
    if (!key->armed) {
        // A button held at power-up or across a restart cannot select a mode.
        if (!pressed && stable_ms >= 300) key->armed = true;
        return KEY_NONE;
    }
    if (pressed != key->down && stable_ms >= 50) {
        key->down = pressed;
        if (!pressed) {
            key->preview = KEY_NONE;
            // Debouncing must not push the release into the next time slot.
            return classify(key->changed_ms - key->pressed_ms);
        }
        key->pressed_ms = key->changed_ms;
    }
    if (pressed && key->down) {
        key_action_t stage = classify(now_ms - key->pressed_ms);
        key->preview = stage == KEY_TAP ? KEY_NONE : stage;
    }
    return KEY_NONE;
}
