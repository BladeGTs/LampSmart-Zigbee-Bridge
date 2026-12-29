// Simulate the ESP Zigbee attribute store, scheduler, and single-item queue.
#include "zigbee.h"
#include "zb_endpoint.h"
#include <assert.h>
#include <stdatomic.h>
#include <string.h>

enum {
    ESP_OK = 0, ESP_ZB_ZCL_STATUS_SUCCESS = 0, ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID = 1,
    ESP_ZB_AF_HA_PROFILE_ID = 0x0104,
    ESP_ZB_ZCL_CLUSTER_ID_ON_OFF = 6, ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL = 8,
    ESP_ZB_ZCL_CLUSTER_ID_COLOR_CONTROL = 0x300, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE = 1,
    ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID = 0, ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID = 0,
    ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_ID = 7,
    ESP_ZB_ZCL_ATTR_TYPE_BOOL = 0x10, ESP_ZB_ZCL_ATTR_TYPE_U8 = 0x20,
    ESP_ZB_ZCL_ATTR_TYPE_U16 = 0x21, pdTRUE = 1,
};
typedef int esp_zb_core_action_callback_id_t;
typedef struct {
    uint8_t status, dst_endpoint;
    uint16_t profile_id, cluster_id, src_short_addr;
    int lqi;
    uint8_t *asdu;
    size_t asdu_length;
} esp_zb_apsde_data_ind_t;
typedef struct { uint8_t type; uint16_t size; void *value; } esp_zb_zcl_attribute_data_t;
typedef struct {
    struct { uint8_t status, dst_endpoint; uint16_t cluster; } info;
    struct { uint16_t id; esp_zb_zcl_attribute_data_t data; } attribute;
} esp_zb_zcl_set_attr_value_message_t;
#define ESP_LOGW(tag, ...) ((void)(tag))
#define ESP_LOGI(tag, ...) ((void)(tag))
#define pdMS_TO_TICKS(ms) (ms)
static int64_t now_us = 1000000, alarm_us;
static int64_t esp_timer_get_time(void) { return now_us; }
static bool esp_zb_lock_acquire(int timeout) { return true; }
static void esp_zb_lock_release(void) {}

typedef bridge_update_t *QueueHandle_t;
static bridge_update_t queued;
static bool pending;
static int updates, writes;
static void xQueueOverwrite(QueueHandle_t q, const bridge_update_t *item)
{
    ++updates;
    *q = *item;
    pending = true;
}
static bool xQueueReceive(QueueHandle_t q, bridge_update_t *out, int wait)
{
    if (!pending) return false;
    pending = false;
    *out = *q;
    return true;
}
static void xQueueReset(QueueHandle_t q) { pending = false; }

typedef void (*alarm_t)(uint8_t);
static alarm_t scheduled;
static void esp_zb_scheduler_alarm_cancel(alarm_t fn, uint8_t arg)
{
    if (scheduled == fn) scheduled = NULL;
}
static void esp_zb_scheduler_alarm(alarm_t fn, uint8_t arg, unsigned delay)
{
    assert(!scheduled && !arg && delay > 0);
    scheduled = fn;
    alarm_us = now_us + delay * 1000;
}
static void flush_alarm(void)
{
    alarm_t fn = scheduled;
    assert(fn);
    scheduled = NULL;
    if (now_us < alarm_us) now_us = alarm_us;
    fn(0);
}

static light_state_t lamp;
static int esp_zb_zcl_set_attribute_val(uint8_t ep, uint16_t cluster, uint8_t role,
                                        uint16_t attr, void *value, bool check);

static enum { RECONNECTING, JOINED } network;
static bool zb_network_joined(void) { return network == JOINED; }
static bool zb_network_started(void) { return true; }
static void zb_network_rx(int lqi) {}
#include "bridge_under_test.inc"

_Static_assert(LAMP_ENDPOINT == 1, "The existing light stays on endpoint one");

// Both hub commands and local writes update the attribute before the callback.
// Echoing local writes exposes accidental feedback into the BLE command queue.
static void change(uint8_t ep, uint16_t cluster, uint16_t attr, void *value)
{
    assert(ep == LAMP_ENDPOINT);
    void *stored = NULL;
    if (cluster == ONOFF && attr == A_POWER) stored = &lamp.on;
    if (cluster == LEVEL && attr == A_LEVEL) stored = &lamp.level;
    if (cluster == COLOR && attr == A_TEMP) stored = &lamp.mireds;
    assert(stored);
    uint8_t type = cluster == ONOFF ? ESP_ZB_ZCL_ATTR_TYPE_BOOL :
                   cluster == LEVEL ? ESP_ZB_ZCL_ATTR_TYPE_U8 : ESP_ZB_ZCL_ATTR_TYPE_U16;
    uint16_t size = cluster == COLOR ? 2 : 1;
    memcpy(stored, value, size);
    esp_zb_zcl_set_attr_value_message_t msg = {{0, ep, cluster}, {attr, {type, size, stored}}};
    assert(action(ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID, &msg) == ESP_OK);
}

static int esp_zb_zcl_set_attribute_val(uint8_t ep, uint16_t cluster, uint8_t role,
                                        uint16_t attr, void *value, bool check)
{
    static bool in_write;
    assert(!in_write && role == SERVER);
    in_write = true;
    ++writes;
    change(ep, cluster, attr, value);
    in_write = false;
    return ESP_ZB_ZCL_STATUS_SUCCESS;
}

static void assert_state(light_state_t actual, light_state_t expected)
{
    assert(actual.on == expected.on && actual.level == expected.level &&
           actual.mireds == expected.mireds);
}

static void check_store(light_state_t expected)
{
    assert_state(lamp, expected);
    assert_state(target, expected);
}

static void expect_update(light_state_t expected, bridge_intent_t kind)
{
    bridge_update_t item;
    assert(bridge_next(&item) && item.intent == kind);
    assert_state(item.state, expected);
    assert(!bridge_next(&item));
}

static void test_local(void)
{
    light_state_t manual = {true, LIGHT_EVENING_LEVEL, LIGHT_MIN_MIREDS};
    assert(bridge_set_local(manual));
    check_store(manual);
    assert(!pending && updates == 0 && !local_write);
    // An unsolicited report of 30% alone does not request the shortcut.
    change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &manual.level);
    expect_update(manual, BRIDGE_UNKNOWN);
    check_store(manual);
    // Two changes before polling leave just the newest snapshot.
    manual.level = 100;
    manual.mireds = LIGHT_MAX_MIREDS;
    change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &manual.level);
    change(LAMP_ENDPOINT, COLOR, A_TEMP, &manual.mireds);
    expect_update(manual, BRIDGE_UNKNOWN);
    check_store(manual);
    change(LAMP_ENDPOINT, ONOFF, A_POWER, &(bool){false});
    assert(pending);
    assert(bridge_set_local(manual));
    assert(!pending && !local_write);
    check_store(manual);
}

static void test_invalid(void)
{
    light_state_t prior = {false, 100, LIGHT_MIN_MIREDS};
    assert(bridge_set_local(prior));
    int before = writes;
    uint8_t one = 1, two = 2, bad = 255;
    uint16_t zero = 0, invalid = UINT16_MAX;
    const uint8_t ep = LAMP_ENDPOINT;
    const uint8_t flag = ESP_ZB_ZCL_ATTR_TYPE_BOOL, u8 = ESP_ZB_ZCL_ATTR_TYPE_U8;
    const uint8_t u16 = ESP_ZB_ZCL_ATTR_TYPE_U16;
    const esp_zb_zcl_set_attr_value_message_t cases[] = {
        {{0, 0, ONOFF}, {A_POWER, {flag, 1, &one}}},
        {{0, 2, ONOFF}, {A_POWER, {flag, 1, &one}}},
        {{0, 2, LEVEL}, {A_LEVEL, {u8, 1, &one}}},
        {{0, 2, COLOR}, {A_TEMP, {u16, 2, &invalid}}},
        {{0, ep, ONOFF}, {A_POWER + 1, {flag, 1, &one}}},
        {{0, ep, ONOFF}, {A_POWER, {u8, 1, &one}}},
        {{0, ep, ONOFF}, {A_POWER, {flag, 1, &two}}},
        {{0, ep, ONOFF}, {A_POWER, {flag, 0, &one}}},
        {{0, ep, ONOFF}, {A_POWER, {flag, 1, NULL}}},
        {{1, ep, ONOFF}, {A_POWER, {flag, 1, &one}}},
        {{0, 1, ONOFF}, {A_POWER, {flag, 1, &two}}},
        {{0, 1, LEVEL}, {A_LEVEL, {u8, 1, &bad}}},
        {{0, 1, LEVEL}, {A_LEVEL + 1, {u8, 1, &one}}},
        {{0, 1, COLOR}, {A_TEMP, {u16, 1, &one}}},
        {{0, 1, COLOR}, {A_TEMP, {u16, 2, &zero}}},
        {{0, 1, COLOR}, {A_TEMP, {u16, 2, &invalid}}},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
        assert(action(ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID, &cases[i]) == ESP_OK);
    const esp_zb_zcl_set_attr_value_message_t valid = {{0, ep, ONOFF}, {A_POWER, {flag, 1, &one}}};
    assert(action(ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID, NULL) == ESP_OK);
    assert(action(ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID + 1, &valid) == ESP_OK);
    network = RECONNECTING;
    assert(action(ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID, &valid) == ESP_OK);
    assert(writes == before && !pending && !scheduled);
    check_store(prior);
}

static void observe(uint16_t cluster, uint8_t *frame, size_t length)
{
    esp_zb_apsde_data_ind_t ind = {
        .profile_id = ESP_ZB_AF_HA_PROFILE_ID, .dst_endpoint = LAMP_ENDPOINT,
        .cluster_id = cluster, .asdu = frame, .asdu_length = length,
    };
    assert(!observe_command(ind));
}

static void request_level(uint8_t command, uint8_t level)
{
    uint8_t zcl[] = {1, 0x44, command, level, 0, 0};
    observe(LEVEL, zcl, sizeof(zcl));
}

static void request_power(bool on)
{
    uint8_t zcl[] = {1, 0x45, on};
    observe(ONOFF, zcl, sizeof(zcl));
    change(LAMP_ENDPOINT, ONOFF, A_POWER, &on);
}

static void test_evening(void)
{
    for (int cmd = 0; cmd <= 4; cmd += 4) {
        for (int rounding = 0; rounding <= 1; ++rounding) {
            light_state_t expected = {true, LIGHT_EVENING_LEVEL, LIGHT_EVENING_MIREDS};
            expected.level += rounding;
            light_state_t prior = {true, 120, LIGHT_MIN_MIREDS};
            assert(bridge_set_local(prior));
            int before = writes;
            request_level(cmd, expected.level);
            assert(!pending);
            change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &expected.level);
            expect_update(expected, BRIDGE_EVENING);
            if (scheduled) flush_alarm();
            assert(!pending && writes == before + 1); // Only CT is mirrored.
            check_store(expected);

            // Same level, different white. The stack need not emit a callback.
            prior.level = expected.level;
            assert(bridge_set_local(prior));
            request_level(cmd, expected.level);
            assert(!pending);
            flush_alarm();
            expect_update(expected, BRIDGE_EVENING);
            check_store(expected);
            // Even the exact same request must reach BLE once, for a lamp
            // that may have been adjusted independently by its physical remote.
            request_level(cmd, expected.level);
            flush_alarm();
            expect_update(expected, BRIDGE_EVENING);
            check_store(expected);
        }
    }
}

static void test_override(void)
{
    light_state_t manual = {true, LIGHT_EVENING_LEVEL, LIGHT_MIN_MIREDS};
    uint16_t white = LIGHT_MAX_MIREDS;
    uint8_t ct[] = {1, 0x46, 0x0a, white & 0xff, white >> 8, 0, 0};
    for (int first = 0; first < 2; ++first) {
        assert(bridge_set_local(manual));
        request_level(4, manual.level);
        if (first) change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &manual.level);
        observe(COLOR, ct, sizeof(ct));
        change(LAMP_ENDPOINT, COLOR, A_TEMP, &white);
        if (!first) change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &manual.level);
        light_state_t expected = manual;
        expected.mireds = white;
        if (scheduled) flush_alarm();
        expect_update(expected, BRIDGE_ADJUST);
        check_store(expected);
    }
    // The hub requests the existing white temperature. No CT attribute change
    // is required to suppress the pending same-level shortcut.
    manual.mireds = white;
    assert(bridge_set_local(manual));
    request_level(4, manual.level);
    observe(COLOR, ct, sizeof(ct));
    if (scheduled) flush_alarm();
    assert(!pending);
    check_store(manual);
    // A replacement level command or a local write cancels a pending repeat.
    assert(bridge_set_local(manual));
    request_level(4, manual.level);
    request_level(4, 120);
    if (scheduled) flush_alarm();
    assert(!pending);
    check_store(manual);
    request_level(4, manual.level);
    assert(bridge_set_local(manual));
    if (scheduled) flush_alarm();
    assert(!pending);
    check_store(manual);
}

static void test_fade(void)
{
    light_state_t state = {true, 50, LIGHT_MIN_MIREDS};
    assert(bridge_set_local(state));
    request_level(4, 120);
    const uint8_t levels[] = {LIGHT_EVENING_LEVEL, LIGHT_EVENING_LEVEL + 1, 120};
    for (size_t i = 0; i < sizeof(levels); ++i) {
        state.level = levels[i];
        change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &state.level);
        expect_update(state, BRIDGE_ADJUST);
    }
    if (scheduled) flush_alarm();
    check_store(state);
    // A late unsolicited report must not activate an expired shortcut.
    request_level(4, LIGHT_EVENING_LEVEL);
    if (scheduled) flush_alarm();
    assert(!pending);
    now_us += 6000000;
    state.level = LIGHT_EVENING_LEVEL;
    change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &state.level);
    expect_update(state, BRIDGE_UNKNOWN);
    if (scheduled) flush_alarm();
    check_store(state);
}

static void test_power(void)
{
    light_state_t manual = {false, LIGHT_EVENING_LEVEL, LIGHT_MIN_MIREDS};
    assert(bridge_set_local(manual));
    request_level(0, manual.level); // No attribute change while switched off.
    if (scheduled) flush_alarm();
    assert(!pending);
    now_us += 3000000;
    request_power(true); // This is a new, standalone ON.
    expect_update((light_state_t){true, manual.level, manual.mireds}, BRIDGE_POWER);
    if (scheduled) flush_alarm();
    assert(!pending);
    assert(bridge_set_local(manual));
    request_power(true); // ON alone restores brightness without changing white.
    manual.on = true;
    expect_update(manual, BRIDGE_POWER);
    if (scheduled) flush_alarm();
    check_store(manual);

    for (int level_first = 0; level_first < 2; ++level_first) {
        assert(bridge_set_local((light_state_t){false, 120, LIGHT_MIN_MIREDS}));
        light_state_t expected = {true, LIGHT_EVENING_LEVEL, LIGHT_EVENING_MIREDS};
        request_level(4, expected.level);
        if (level_first) change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &expected.level);
        request_power(true);
        if (!level_first) change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &expected.level);
        expect_update(expected, BRIDGE_EVENING);
        if (scheduled) flush_alarm();
        check_store(expected);
    }
    assert(bridge_set_local(manual));
    request_level(4, manual.level);
    request_power(false);
    manual.on = false;
    expect_update(manual, BRIDGE_POWER);
    if (scheduled) flush_alarm();
    assert(!pending);
    check_store(manual);
    request_power(true);
    manual.on = true;
    expect_update(manual, BRIDGE_POWER);
    if (scheduled) flush_alarm();
    check_store(manual);
}

static void offer_next(bridge_filter_t *filter, light_state_t current)
{
    bridge_update_t item;
    assert(bridge_next(&item));
    bridge_offer(filter, item.state, current, now_us, item.intent);
    assert(!bridge_next(&item));
}

static void test_repeat_power(void)
{
    for (int on = 0; on <= 1; ++on) {
        light_state_t state = {!on, 145, LIGHT_MIN_MIREDS};
        assert(bridge_set_local(state));
        request_power(on);
        state.on = on;
        assert(bridge_take_power_request() && !bridge_take_power_request());
        expect_update(state, BRIDGE_POWER);
        assert(!scheduled);

        // The remote now switches the physical light the other way. Nothing
        // updates the Zigbee attributes. The hub repeats the first command.
        now_us += 4000000;
        uint8_t frame[] = {0x11, 0x46, on};
        int before = updates;
        observe(ONOFF, frame, sizeof(frame));
        assert(bridge_take_power_request() && !bridge_take_power_request());
        assert(!pending && scheduled && alarm_us == now_us + 100000);
        flush_alarm();
        assert(updates == before + 1);
        bridge_filter_t filter = {0};
        offer_next(&filter, state);
        assert(filter.intent == BRIDGE_POWER && filter.on_only == on);
        assert(bridge_due(&filter, now_us + (on ? 200000 : 0)));
        assert_state(filter.latest, state);
        check_store(state);
        // No second transmission for a delayed attribute notification.
        now_us += 20000;
        change(LAMP_ENDPOINT, ONOFF, A_POWER, &state.on);
        now_us += 700000;
        change(LAMP_ENDPOINT, ONOFF, A_POWER, &state.on);
        assert(!pending && !scheduled && updates == before + 1);

        // Even inside the echo guard, a new command with its own callback wins.
        request_power(on);
        expect_update(state, BRIDGE_POWER);
        assert(!scheduled && updates == before + 2);
    }
}

static void test_repeat_cancellation(void)
{
    light_state_t off = {false, 150, LIGHT_MIN_MIREDS};
    uint8_t frame[] = {1, 0x23, 0};
    assert(bridge_set_local(off));
    observe(ONOFF, frame, sizeof(frame));
    assert(scheduled);
    request_power(true);
    light_state_t on = {true, off.level, off.mireds};
    expect_update(on, BRIDGE_POWER);
    assert(!scheduled);

    frame[2] = 1;
    observe(ONOFF, frame, sizeof(frame));
    assert(scheduled);
    request_level(4, 120);
    assert(!scheduled && !pending);
    on.level = 120;
    change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &on.level);
    expect_update(on, BRIDGE_ADJUST);
    // A trailing ON without a power callback must not supersede a level.
    observe(ONOFF, frame, sizeof(frame));
    assert(!pending && !scheduled);

    now_us += 4000000;
    observe(ONOFF, frame, sizeof(frame));
    assert(scheduled);
    assert(bridge_set_local(off));
    assert(!pending && !scheduled);
    frame[2] = 0;
    observe(ONOFF, frame, sizeof(frame));
    assert(scheduled);
    network = RECONNECTING;
    flush_alarm();
    assert(!pending && !scheduled);
    network = JOINED;
    check_store(off);
}

static void test_repeat_evening_order(void)
{
    light_state_t state = {true, LIGHT_EVENING_LEVEL, LIGHT_MIN_MIREDS};
    uint8_t on[] = {1, 0x47, 1};
    assert(bridge_set_local(state));
    observe(ONOFF, on, sizeof(on));
    request_level(4, state.level);
    observe(ONOFF, on, sizeof(on));
    flush_alarm();
    state.mireds = LIGHT_EVENING_MIREDS;
    expect_update(state, BRIDGE_EVENING);
    assert(!scheduled);

    state.on = false;
    assert(bridge_set_local(state));
    request_level(4, state.level);
    uint8_t off[] = {1, 0x48, 0};
    observe(ONOFF, off, sizeof(off));
    flush_alarm();
    expect_update(state, BRIDGE_POWER);
    assert(!scheduled);
}

static void test_repeat_frame_validation(void)
{
    light_state_t state = {false, 150, LIGHT_MIN_MIREDS};
    assert(bridge_set_local(state));
    uint8_t frame[] = {1, 0x47, 0, 0};
    esp_zb_apsde_data_ind_t valid = {
        .profile_id = ESP_ZB_AF_HA_PROFILE_ID, .dst_endpoint = LAMP_ENDPOINT,
        .cluster_id = ONOFF,
        .asdu = frame, .asdu_length = 3,
    };
    for (int i = 0; i < 13; ++i) {
        esp_zb_apsde_data_ind_t bad = valid;
        frame[0] = 1;
        frame[2] = 0;
        switch (i) {
        case 0: bad.status = 1; break;
        case 1: bad.dst_endpoint++; break;
        case 2: bad.profile_id++; break;
        case 3: bad.src_short_addr = 7; break;
        case 4: bad.asdu_length = 2; break;
        case 5: bad.asdu_length = 4; break;
        case 6: bad.asdu = NULL; break;
        case 7: frame[0] = 0x05; break; // manufacturer specific
        case 8: frame[0] = 0x09; break; // wrong direction
        case 9: frame[0] = 0x21; break; // reserved bit
        case 10: frame[2] = 2; break; // Toggle
        case 11: network = RECONNECTING; break;
        case 12: frame[2] = 1; break; // state transition belongs to the stack
        }
        assert(!observe_command(bad));
        assert(!scheduled && !pending);
        network = JOINED;
    }
    frame[2] = 0;
    assert(!observe_command(valid));
    flush_alarm();
    expect_update(state, BRIDGE_POWER);
}

static void test_filter(void)
{
    for (int repeat = 0; repeat <= 1; ++repeat) {
        light_state_t expected = {true, LIGHT_EVENING_LEVEL + repeat, LIGHT_EVENING_MIREDS};
        light_state_t current = {false, repeat ? expected.level : 120, LIGHT_MIN_MIREDS};
        bridge_filter_t filter = {0};
        assert(bridge_set_local(current));
        request_power(true);
        offer_next(&filter, current);
        assert(filter.pending && filter.on_only && filter.intent == BRIDGE_POWER);

        now_us += 20000;
        request_level(4, expected.level);
        if (repeat) flush_alarm();
        else change(LAMP_ENDPOINT, LEVEL, A_LEVEL, &expected.level);
        assert(!bridge_due(&filter, now_us));
        offer_next(&filter, current);
        assert(!filter.on_only && filter.intent == BRIDGE_EVENING);
        assert_state(filter.latest, expected);
        // A trailing ON sent with the level must not turn it back into ON-only.
        request_power(true);
        offer_next(&filter, current);
        assert(!filter.on_only && filter.intent == BRIDGE_EVENING);
        assert_state(filter.latest, expected);
        if (scheduled) flush_alarm();
        assert(!pending);

        // A new explicit temperature overrides even a queued moon command.
        uint16_t white = LIGHT_MAX_MIREDS;
        uint8_t ct[] = {1, 0x47, 0x0a, white & 0xff, white >> 8, 0, 0};
        observe(COLOR, ct, sizeof(ct));
        change(LAMP_ENDPOINT, COLOR, A_TEMP, &white);
        offer_next(&filter, current);
        expected.mireds = white;
        assert(filter.pending && !filter.on_only && filter.intent == BRIDGE_ADJUST);
        assert_state(filter.latest, expected);
        check_store(expected);
    }
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    requested = &queued;
    network = JOINED;
    if (!strcmp(argv[1], "local")) test_local();
    else if (!strcmp(argv[1], "invalid")) test_invalid();
    else if (!strcmp(argv[1], "evening")) test_evening();
    else if (!strcmp(argv[1], "override")) test_override();
    else if (!strcmp(argv[1], "fade")) test_fade();
    else if (!strcmp(argv[1], "power")) test_power();
    else if (!strcmp(argv[1], "repeat")) test_repeat_power();
    else if (!strcmp(argv[1], "cancel")) test_repeat_cancellation();
    else if (!strcmp(argv[1], "priority")) test_repeat_evening_order();
    else if (!strcmp(argv[1], "frames")) test_repeat_frame_validation();
    else if (!strcmp(argv[1], "filter")) test_filter();
    else assert(false);
}
