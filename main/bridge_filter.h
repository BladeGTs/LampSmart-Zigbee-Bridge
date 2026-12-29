#pragma once

#include "light_state.h"
#include <stddef.h>

typedef enum { BRIDGE_UNKNOWN, BRIDGE_POWER, BRIDGE_ADJUST, BRIDGE_EVENING } bridge_intent_t;

typedef struct {
    light_state_t state;
    bridge_intent_t intent;
} bridge_update_t;

typedef struct {
    bool pending;
    bool on_only;
    light_state_t latest;
    int64_t send_at;
    int64_t first_at;
    bridge_intent_t intent;
} bridge_filter_t;

bridge_intent_t bridge_zcl_intent(uint16_t cluster, const uint8_t *frame, size_t size);
// Only an explicit absolute level request can select the evening shortcut.
uint8_t bridge_evening_target(uint16_t cluster, const uint8_t *frame, size_t size);
void bridge_offer(bridge_filter_t *f, light_state_t incoming, light_state_t current,
                  int64_t now_us, bridge_intent_t intent);
bool bridge_due(const bridge_filter_t *f, int64_t now_us);
