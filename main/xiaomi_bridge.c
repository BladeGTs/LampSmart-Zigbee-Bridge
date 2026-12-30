#include "xiaomi_bridge.h"

#include <inttypes.h>
#include <stdio.h>
#include "esp_timer.h"
#include "xiaomi_radio.h"
#include "xiaomi_session.h"
#include "zigbee.h"

// The bar only understands relative changes and a power toggle. Keep a
// separate estimate for its 16 detents. Never transmit as part of boot.
#define STATE_KEY "bar_state"
#define STATE_VERSION 1ULL
#define STEPS 15
#define LIMIT_PULSES (STEPS + 3)
#define STEP_INTERVAL_US 80000
#define RANGE (LIGHT_MAX_MIREDS - LIGHT_MIN_MIREDS)

typedef struct {
    int remaining, after_stop;  // Positive for brighter, negative for dimmer.
    uint8_t target;
    int64_t next;
} level_motion_t;

typedef struct {
    nvs_handle_t settings;
    uint32_t id;
    bool enabled, watching, pending, publish, force_limit;
    bool level_known, temp_known, level_deferred, temp_deferred;
    uint8_t stopped_level;
    light_state_t state, goal;
    level_motion_t motion;
    int64_t first, due, save_at, retry_rx, publish_at;
    unsigned requests, packets, turns;
    int64_t seen_until[256];
} monitor_t;
static monitor_t bar;

static int level_index(uint8_t l) { return ((l - 1) * STEPS + 126) / 253; }
static int temp_index(uint16_t m) { return ((LIGHT_MAX_MIREDS - m) * STEPS + RANGE / 2) / RANGE; }
static int bounded(int i) { return i < 0 ? 0 : i > STEPS ? STEPS : i; }
static uint8_t level_value(int i) { return 1 + (bounded(i) * 253 + STEPS / 2) / STEPS; }
static uint16_t temp_value(int i) { return LIGHT_MAX_MIREDS - (bounded(i) * RANGE + STEPS / 2) / STEPS; }

static void changed(int64_t now)
{
    bar.publish = true;
    bar.publish_at = now;
    bar.save_at = now + 3000000;
}

static void persist(int64_t now)
{
    // One atomic value tied to this puck. No old command is replayed on boot.
    uint64_t value = (STATE_VERSION << 56) | ((uint64_t)bar.id << 32) |
        ((uint64_t)bar.state.mireds << 16) | ((uint64_t)bar.state.level << 8) |
        (bar.temp_deferred << 2) | (bar.level_deferred << 1) | bar.state.on;
    esp_err_t err = nvs_set_u64(bar.settings, STATE_KEY, value);
    if (err == ESP_OK) err = nvs_commit(bar.settings);
    bar.save_at = 0;
    if (err != ESP_OK) {
        printf("ERR BAR state save %s\n", esp_err_to_name(err));
        bar.save_at = now + 30000000;
    }
}

const light_state_t *xiaomi_bridge_init(nvs_handle_t settings)
{
    bar = (monitor_t){.settings = settings};
    if (!xiaomi_session_remote(settings, &bar.id)) return NULL;
    bar.enabled = true;
    bar.state = (light_state_t){true, 127, LIGHT_DEFAULT_MIREDS};
    uint64_t value;
    if (nvs_get_u64(settings, STATE_KEY, &value) == ESP_OK &&
        value >> 32 == (STATE_VERSION << 24 | bar.id)) {
        uint8_t level = value >> 8;
        uint16_t temp = value >> 16;
        if (level && level < 255 && temp >= LIGHT_MIN_MIREDS && temp <= LIGHT_MAX_MIREDS) {
            bar.state = (light_state_t){value & 1, level, temp};
            bar.level_deferred = (value & 2) != 0;
            bar.temp_deferred = (value & 4) != 0;
        }
    }
    return &bar.state;
}

bool xiaomi_bridge_listening(void)
{
    return bar.watching || xiaomi_session_active();
}

// The transceiver cannot listen during its own transmission. Resume RX
// between brightness steps so a turn of the puck can take control.
static bool transmit(bar_action_t action, unsigned steps)
{
    bar.watching = false;
    bool ok = xiaomi_session_send(bar.settings, action, steps);
    if (ok) ++bar.packets;
    return ok;
}

static bool move_temperature(int to)
{
    int from = temp_index(bar.state.mireds);
    if (!bar.temp_known || to == 0 || to == STEPS) {
        from = to <= STEPS / 2 ? 0 : STEPS;
        bar.temp_known = false;
        if (!transmit(from ? BAR_COOLER : BAR_WARMER, STEPS)) return false;
    }
    if (from != to && !transmit(to > from ? BAR_COOLER : BAR_WARMER,
                                to > from ? to - from : from - to)) {
        bar.temp_known = false;
        return false;
    }
    bar.temp_known = true;
    return true;
}

static void plan_level(uint8_t target, int64_t now)
{
    const int to = level_index(target);
    level_motion_t motion = {.target = target, .next = now};
    // A single large delta has no acknowledgement and may leave the bar
    // short of the end. Use individually numbered detents, with a small
    // margin only while moving towards a stop (where extra steps saturate).
    if (!bar.level_known || target == 254 || target <= 3) {
        const int stop = to <= STEPS / 2 ? 0 : STEPS;
        motion.remaining = stop ? LIMIT_PULSES : -LIMIT_PULSES;
        motion.after_stop = to - stop;
        bar.level_known = false;
    } else {
        motion.remaining = to - level_index(bar.state.level);
        if (!motion.remaining) bar.state.level = target;
    }
    bar.motion = motion;
}

static void step_level(int64_t now)
{
    level_motion_t *m = &bar.motion;
    if (!m->remaining || now < m->next) return;
    const int direction = m->remaining > 0 ? 1 : -1;
    if (!transmit(direction > 0 ? BAR_BRIGHTER : BAR_DIMMER, 1)) {
        bar.level_known = false;
        *m = (level_motion_t){0};
        changed(now);
        return;
    }
    bar.state.level = level_value(level_index(bar.state.level) + direction);
    m->next = now + STEP_INTERVAL_US;
    m->remaining -= direction;
    if (m->remaining) return;
    bar.level_known = true;
    if (m->after_stop) {
        m->remaining = m->after_stop;
        m->after_stop = 0;
        return;
    }
    bar.state.level = m->target;
    changed(now);
    printf("ZB bar ep=2 level=%u complete tx=%u\n", bar.state.level, bar.packets);
}

static void apply_goal(int64_t now)
{
    bar.pending = false;
    light_state_t goal = bar.goal;
    // Coalesced OFF callbacks can all carry the old target. Discard it
    // once, after debouncing, so ON cannot revive the cancelled motion.
    if (!goal.on && goal.level == bar.stopped_level) goal.level = bar.state.level;
    bar.stopped_level = 0;
    const bool force = bar.force_limit;
    bar.force_limit = false;
    const unsigned before = bar.packets;
    // If a radio error occurs, stop this request. A toggle may already
    // have reached the light. Blind retries could invert its state.
    if (goal.on != bar.state.on) {
        if (!transmit(BAR_TOGGLE, 1)) goto done;
        bar.state.on = goal.on;
    }
    if (!goal.on) {
        if (goal.level != bar.state.level) bar.level_deferred = true;
        if (goal.mireds != bar.state.mireds) bar.temp_deferred = true;
        bar.state = goal;
    } else {
        if (bar.level_deferred) bar.level_known = false;
        if (bar.temp_deferred) bar.temp_known = false;
        if (bar.temp_deferred || goal.mireds != bar.state.mireds) {
            if (!move_temperature(temp_index(goal.mireds))) goto done;
            bar.temp_deferred = false;
            bar.state.mireds = goal.mireds;
        }
        if (!bar.motion.remaining && (force || bar.level_deferred || goal.level != bar.state.level)) {
            plan_level(goal.level, now + (before == bar.packets ? 0 : STEP_INTERVAL_US));
            bar.level_deferred = false;
        }
    }
done:
    changed(now);
    printf("ZB bar ep=2 on=%d level=%u mireds=%u target=%u tx=%u\n",
           bar.state.on, bar.state.level, bar.state.mireds, goal.level, bar.packets);
}

static void cancel_request(void)
{
    bar.motion = (level_motion_t){0};
    bar.stopped_level = 0;
    bar.pending = bar.force_limit = false;
}

static void local_change(bar_action_t action, int amount, int64_t now)
{
    switch (action) {
    case BAR_SYNC_ON: case BAR_SYNC_OFF:
        bar.state.on = action == BAR_SYNC_ON;
        bar.level_known = bar.temp_known = false;
        bar.level_deferred = bar.temp_deferred = false;
        break;
    case BAR_TOGGLE:
        bar.state.on = !bar.state.on;
        break;
    case BAR_BRIGHTER: case BAR_DIMMER:
        bar.state.level = level_value(level_index(bar.state.level) +
                                      (action == BAR_BRIGHTER ? amount : -amount));
        bar.level_deferred = false;
        break;
    case BAR_WARMER: case BAR_COOLER:
        bar.state.mireds = temp_value(temp_index(bar.state.mireds) +
                                     (action == BAR_COOLER ? amount : -amount));
        bar.temp_deferred = false;
        break;
    default: return;
    }
    cancel_request();
    changed(now);
}

static void observe_puck(xiaomi_packet_t pkt, int64_t now)
{
    if (pkt.id != bar.id) return;
    // One action is broadcast repeatedly. Restrict deduplication to a
    // short window so a wrapping or restarted counter remains usable.
    if (now < bar.seen_until[pkt.counter]) return;
    int step = (int8_t)pkt.option;
    if (step < -STEPS || step > STEPS) return;
    bar_action_t action;
    switch (pkt.command) {
    case 1: action = BAR_TOGGLE; break;
    case 2: case 3: action = step < 0 ? BAR_WARMER : BAR_COOLER; break;
    case 4: case 5: action = step < 0 ? BAR_DIMMER : BAR_BRIGHTER; break;
    case 6: // Physical long press selects a preset. Its exact levels are unknown.
        cancel_request();
        bar.level_known = bar.temp_known = false;
        return;
    default: return;
    }
    if (!step && action != BAR_TOGGLE) return;
    bar.seen_until[pkt.counter] = now + 1000000;
    ++bar.turns;
    if (!bar.state.on && action != BAR_TOGGLE) {
        // A rotation while off is not proof of power-on. Keep values the
        // user explicitly scheduled for the next ON and re-anchor later.
        bar.level_known = bar.temp_known = false;
        return;
    }
    local_change(action, step < 0 ? -step : step, now);
    printf("BAR puck seq=%u cmd=%u step=%d on=%d level=%u mireds=%u\n",
           pkt.counter, pkt.command, step, bar.state.on, bar.state.level, bar.state.mireds);
}

static void watch_puck(int64_t now)
{
    if (now < bar.retry_rx) return;
    esp_err_t err = ESP_OK;
    if (!bar.watching) {
        err = xiaomi_radio_listen(68);
        bar.watching = err == ESP_OK;
    }
    for (unsigned i = 0; i < 3 && err == ESP_OK; ++i) {
        uint8_t raw[XIAOMI_RX_SIZE];
        bool available;
        err = xiaomi_radio_read(raw, &available);
        if (err != ESP_OK || !available) break;
        xiaomi_packet_t packet;
        if (xiaomi_decode(raw, sizeof(raw), &packet)) observe_puck(packet, now);
    }
    if (err != ESP_OK) {
        xiaomi_radio_stop();
        bar.watching = false;
        bar.retry_rx = now + 10000000;
        printf("WARN BAR monitor %s\n", esp_err_to_name(err));
    }
}

void xiaomi_bridge_poll(void)
{
    xiaomi_session_poll();
    if (!bar.enabled) return;
    int64_t now = esp_timer_get_time();
    light_state_t input;
    bool received = bridge_bar_next(&input);
    const uint8_t limit = bridge_bar_take_limit();
    // A repeated MoveToLevel may not generate an attribute callback.
    // Never infer a repeat from a temperature, power or reporting callback.
    if (!received && limit && !bar.pending && !bar.motion.remaining &&
        bar.state.on && bar.state.level == limit) {
        input = bar.state;
        received = true;
    }
    if (received) {
        ++bar.requests;
        if (!xiaomi_session_active()) {
            if (bar.motion.remaining && (!input.on || input.level != bar.motion.target)) {
                if (!input.on) bar.stopped_level = bar.motion.target;
                bar.motion = (level_motion_t){0};
            }
            if (!bar.pending || input.level != bar.goal.level || !input.on) bar.force_limit = false;
            if (limit && input.on && input.level == limit && !bar.motion.remaining)
                bar.force_limit = true;
            if (!bar.pending) bar.first = now;
            bar.pending = true;
            bar.goal = input;
            bar.due = now + 200000;
            if (bar.due > bar.first + 1000000) bar.due = bar.first + 1000000;
        } else {
            // Training never sends light commands, even after it times out.
            bar.publish = true;
        }
    }
    if (!xiaomi_session_active()) {
        if (bar.watching) watch_puck(now);
        if (bar.pending && now >= bar.due) apply_goal(now);
        // A superseding level or OFF already cancelled the motion. An echo
        // of the current target must not pause or restart the series.
        step_level(now);
        if (!bar.watching) watch_puck(now);
    }
    if (!bar.pending && !bar.motion.remaining && bar.publish && now >= bar.publish_at) {
        bar.publish = !bridge_bar_set_local(bar.state);
        bar.publish_at = now + 250000;
    }
    if (!bar.pending && !bar.motion.remaining && bar.save_at && now >= bar.save_at) persist(now);
}

void xiaomi_bridge_command(bar_action_t action)
{
    if (action == BAR_SYNC_ON || action == BAR_SYNC_OFF) {
        if (!bar.enabled || xiaomi_session_active()) {
            puts("ERR BAR sync requires a configured idle bar");
            return;
        }
        local_change(action, 0, esp_timer_get_time());
        printf("BAR sync on=%d (no transmission)\n", bar.state.on);
        return;
    }
    if (action == BAR_LISTEN || action == BAR_STOP || action == BAR_CHECK ||
        (action >= BAR_BRIGHTER && action <= BAR_TOGGLE)) bar.watching = false;
    if (action == BAR_LISTEN && (bar.pending || bar.motion.remaining)) {
        cancel_request();
        bar.publish = true;
    }
    if (xiaomi_session_command(bar.settings, action) && bar.enabled) {
        ++bar.packets;
        local_change(action, 1, esp_timer_get_time());
    }
    if (action == BAR_SAVE && !xiaomi_session_active()) {
        uint32_t id;
        if (xiaomi_session_remote(bar.settings, &id) && (!bar.enabled || id != bar.id)) {
            if (bar.enabled) {
                xiaomi_bridge_init(bar.settings);
                changed(esp_timer_get_time());
            } else puts("BAR restart required to register endpoint 2");
        }
    }
    if (action == BAR_STATUS) {
        printf("BAR ep=%d hub_seen=%d monitor=%d on=%d level=%u mireds=%u zb_rx=%u tx=%u puck=%u\n",
               bar.enabled ? 2 : 0, bridge_bar_seen(), bar.watching, bar.state.on,
               bar.state.level, bar.state.mireds, bar.requests, bar.packets, bar.turns);
    }
}
