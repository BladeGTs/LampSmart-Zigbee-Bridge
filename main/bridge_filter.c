#include "bridge_filter.h"

// Only inspect standard, client-to-server, cluster-specific commands. The
// Zigbee stack remains responsible for validating and applying each command.
bridge_intent_t bridge_zcl_intent(uint16_t cluster, const uint8_t *frame, size_t size)
{
    if (!frame || size < 3 || (frame[0] & 0x0f) != 1) return BRIDGE_UNKNOWN;
    const uint8_t cmd = frame[2];
    // Off, On and Toggle have no payload. Only the default-response flag may vary.
    if (cluster == 0x0006 && size == 3 && (frame[0] & 0xe0) == 0 && cmd <= 2)
        return BRIDGE_POWER;
    if (cluster == 0x0008 && cmd < 8) {
        // Move to Level, Move, Step (with or without OnOff), Stop.
        static const uint8_t min_len[] = {6, 5, 7, 0};
        if (min_len[cmd & 3] && size >= min_len[cmd & 3]) return BRIDGE_ADJUST;
    }
    if (cluster == 0x0300 && ((cmd == 0x0a && size >= 7) ||
                              (cmd == 0x4b && size >= 10) || (cmd == 0x4c && size >= 12)))
        return BRIDGE_ADJUST;
    return BRIDGE_UNKNOWN;
}

uint8_t bridge_evening_target(uint16_t cluster, const uint8_t *frame, size_t size)
{
    if (cluster != 8 || bridge_zcl_intent(cluster, frame, size) != BRIDGE_ADJUST ||
        (frame[2] != 0 && frame[2] != 4)) return 0;
    return (frame[3] == LIGHT_EVENING_LEVEL || frame[3] == LIGHT_EVENING_LEVEL + 1)
           ? frame[3] : 0;
}

void bridge_offer(bridge_filter_t *f, light_state_t incoming, light_state_t current,
                  int64_t now_us, bridge_intent_t intent)
{
    // The coordinator sends multiple level updates during one fade. Wait for
    // the final one, but keep a long manual slider drag responsive.
    if (!f->pending || !f->latest.on) {
        f->first_at = now_us;
        f->intent = BRIDGE_UNKNOWN;
    }
    f->pending = true;
    f->on_only = false;
    if (!incoming.on) {
        f->intent = BRIDGE_POWER;
        // A fade to off can publish level 1 before the final OnOff attribute.
        f->latest = current;
        f->latest.on = false;
        f->send_at = now_us;
        return;
    }
    if (intent == BRIDGE_ADJUST || intent == BRIDGE_EVENING ||
        (intent == BRIDGE_POWER && f->intent != BRIDGE_ADJUST && f->intent != BRIDGE_EVENING))
        f->intent = intent;
    if (f->intent == BRIDGE_EVENING &&
        (incoming.mireds != LIGHT_EVENING_MIREDS ||
         (incoming.level != LIGHT_EVENING_LEVEL && incoming.level != LIGHT_EVENING_LEVEL + 1)))
        f->intent = BRIDGE_ADJUST;
    if (f->intent != BRIDGE_ADJUST && f->intent != BRIDGE_EVENING &&
        !current.on && incoming.level == 1 && current.level > 1)
        incoming.level = current.level;
    // Older coordinators may expose only the restored attributes. An explicit
    // level/temperature command always takes precedence, even at the same value.
    if (f->intent == BRIDGE_POWER ||
        (f->intent == BRIDGE_UNKNOWN && !current.on &&
         incoming.level == current.level && incoming.mireds == current.mireds)) {
        f->on_only = true;
        incoming = current;
        incoming.on = true;
    }
    f->latest = incoming;
    f->send_at = now_us + 200000;
    if (f->send_at > f->first_at + 1000000) f->send_at = f->first_at + 1000000;
}

bool bridge_due(const bridge_filter_t *f, int64_t now_us)
{
    return f->pending && now_us >= f->send_at;
}
