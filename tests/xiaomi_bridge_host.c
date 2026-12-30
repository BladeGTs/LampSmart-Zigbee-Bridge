// Endpoint 2 host integration. Observe the real encoded transmissions, the
// attributes published to Zigbee and the state committed to NVS.
#include <assert.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int esp_err_t;
typedef uint32_t nvs_handle_t;
enum { ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_NVS_NOT_FOUND = 0x1102 };
#include "xiaomi_radio.h"
#include "xiaomi_session.h"
#include "zigbee.h"

enum { HANDLE = 88, PUCK = 0x928ab7, OTHER = 0x120378 };
static int64_t clock_us = 1000000;
static uint32_t stored_id = PUCK, staged_id;
static uint64_t stored_state, staged_state;
static bool has_state, dirty_state, dirty_id;
static unsigned state_commits;
static light_state_t attributes;
static bool queued, seen_request;
static uint8_t explicit_limit;
static bool listening, ready, fail_tx;
static uint8_t fifo[XIAOMI_RX_SIZE];
static unsigned attempts;
static xiaomi_packet_t packets[128];
static int64_t sent_at[128];

int64_t esp_timer_get_time(void) { return clock_us; }
uint32_t esp_random(void) { return 0x1234fed0; }
const char *esp_err_to_name(esp_err_t err) { return err ? "ERROR" : "OK"; }

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *value)
{
    assert(handle == HANDLE && !strcmp(key, "bar_id") && value);
    if (!stored_id) return ESP_ERR_NVS_NOT_FOUND;
    *value = stored_id;
    return ESP_OK;
}

esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value)
{
    assert(handle == HANDLE && !strcmp(key, "bar_id"));
    staged_id = value;
    dirty_id = true;
    return ESP_OK;
}

esp_err_t nvs_get_u64(nvs_handle_t handle, const char *key, uint64_t *value)
{
    assert(handle == HANDLE && !strcmp(key, "bar_state") && value);
    if (!has_state) return ESP_ERR_NVS_NOT_FOUND;
    *value = stored_state;
    return ESP_OK;
}

esp_err_t nvs_set_u64(nvs_handle_t handle, const char *key, uint64_t value)
{
    assert(handle == HANDLE && !strcmp(key, "bar_state"));
    staged_state = value;
    dirty_state = true;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(handle == HANDLE);
    if (dirty_id) stored_id = staged_id;
    if (dirty_state) {
        stored_state = staged_state;
        has_state = true;
        ++state_commits;
    }
    dirty_id = dirty_state = false;
    return ESP_OK;
}

bool bridge_bar_next(light_state_t *out)
{
    if (!queued) return false;
    *out = attributes;
    queued = false;
    return true;
}

bool bridge_bar_seen(void) { return seen_request; }

uint8_t bridge_bar_take_limit(void)
{
    uint8_t value = explicit_limit;
    explicit_limit = 0;
    return value;
}

bool bridge_bar_set_local(light_state_t state)
{
    if (queued) return false;
    attributes = state;
    return true;
}

esp_err_t xiaomi_radio_probe(void) { return ESP_OK; }

esp_err_t xiaomi_radio_listen(uint8_t channel)
{
    assert(channel == 6 || channel == 15 || channel == 43 || channel == 68);
    listening = true;
    return ESP_OK;
}

esp_err_t xiaomi_radio_stop(void)
{
    listening = ready = false;
    return ESP_OK;
}

esp_err_t xiaomi_radio_read(uint8_t raw[XIAOMI_RX_SIZE], bool *available)
{
    assert(listening);
    *available = ready;
    if (ready) memcpy(raw, fifo, sizeof(fifo));
    ready = false;
    return ESP_OK;
}

esp_err_t xiaomi_radio_send(const uint8_t raw[XIAOMI_PACKET_SIZE])
{
    xiaomi_radio_stop();
    assert(attempts < sizeof(packets) / sizeof(packets[0]));
    xiaomi_packet_t *p = &packets[attempts];
    assert(xiaomi_decode(raw, XIAOMI_PACKET_SIZE, p) && p->id == PUCK);
    assert(p->command >= 1 && p->command <= 5); // No reset/pair.
    for (unsigned i = 0; i < attempts; ++i) assert(p->counter != packets[i].counter);
    if (p->command == 4 || p->command == 5) {
        assert((int8_t)p->option == (p->command == 4 ? 1 : -1));
        if (attempts && packets[attempts - 1].command >= 4)
            assert(clock_us - sent_at[attempts - 1] >= 80000);
    }
    sent_at[attempts] = clock_us;
    ++attempts;
    return fail_tx ? ESP_FAIL : ESP_OK;
}

#include "xiaomi_session.c"
#include "xiaomi_bridge.c"

static void advance_ms(unsigned n)
{
    while (n--) {
        clock_us += 1000;
        xiaomi_bridge_poll();
    }
}

static void request(bool on, uint8_t level, uint16_t mireds)
{
    attributes = (light_state_t){on, level, mireds};
    seen_request = queued = true;
    advance_ms(1);
}

// Unlike an attribute callback, an explicit request for the current end
// position can arrive even if the Zigbee stack suppresses unchanged writes.
static void repeat_limit(uint8_t level)
{
    assert(level == 254 || (level >= 1 && level <= 3));
    explicit_limit = level;
    advance_ms(1);
}

static void wait_for_attempts(unsigned count)
{
    for (unsigned i = 0; i < 3500 && attempts < count; ++i) advance_ms(1);
    assert(attempts == count);
}

static void check_sweep(unsigned first, unsigned end, uint8_t direction)
{
    // At least 15 useful steps and two losses, with bounded overshoot.
    assert(end >= first + 17 && end <= first + 23);
    for (unsigned i = first; i < end; ++i) {
        assert(packets[i].command == direction);
        if (i > first) assert(sent_at[i] - sent_at[i - 1] <= 150000);
    }
}

// Replay the actual decoded radio stream into 16 possible initial lamp
// states. Losing any pair of distinct commands must still reach maximum.
static void check_max_with_loss(unsigned first, unsigned end)
{
    check_sweep(first, end, 4);
    for (unsigned start = 0; start <= 15; ++start) {
        for (unsigned lost_a = first; lost_a + 1 < end; ++lost_a) {
            for (unsigned lost_b = lost_a + 1; lost_b < end; ++lost_b) {
                unsigned physical_level = start;
                for (unsigned i = first; i < end; ++i) {
                    if (i == lost_a || i == lost_b) continue;
                    if (physical_level < 15) physical_level += packets[i].option;
                }
                assert(physical_level == 15);
            }
        }
    }
}

static void receive_frame(uint32_t id, uint8_t counter, uint8_t command, int8_t delta, bool corrupt)
{
    assert(listening && !ready);
    assert(xiaomi_encode(&(xiaomi_packet_t){id, counter, command, (uint8_t)delta}, fifo));
    if (corrupt) fifo[16] ^= 0x40;
    ready = true;
    advance_ms(35);
    assert(!ready);
}

static void press(uint32_t id, uint8_t counter, bool corrupt)
{
    receive_frame(id, counter, 1, 0, corrupt);
}

int main(int argc, char **argv)
{
    assert(argc >= 2);
    const char *scenario = argv[1];
    if (!strcmp(scenario, "missing")) stored_id = 0;
    if (!strcmp(scenario, "invalid")) stored_id = 0x1000000;
    if (argc == 3) {
        stored_state = strtoull(argv[2], NULL, 16);
        has_state = true;
    }
    if (!strcmp(scenario, "different-id")) stored_id = OTHER;
    const light_state_t *initial = xiaomi_bridge_init(HANDLE);
    if (!stored_id || stored_id > 0xffffff) {
        assert(!initial);
        advance_ms(7000);
        assert(!attempts && !state_commits && !listening);
        return 0;
    }
    assert(initial);
    attributes = *initial;
    advance_ms(1000);
    assert(!attempts);
    if (!strcmp(scenario, "restore") || !strcmp(scenario, "resume")) {
        assert(!attributes.on && attributes.level == 254);
        advance_ms(10000);
        assert(!attempts);
        if (!strcmp(scenario, "resume")) {
            assert(attributes.mireds == LIGHT_MAX_MIREDS);
            request(true, 254, LIGHT_MAX_MIREDS);
            advance_ms(3500);
            assert(attempts >= 3 && packets[0].command == 1);
            unsigned warm = 0;
            for (unsigned i = 1; i < attempts; ++i) {
                if (packets[i].command == 4) continue;
                assert(packets[i].command == 3 && (int8_t)packets[i].option == -15);
                ++warm;
            }
            assert(warm == 1 && attempts >= 19 && attempts <= 25);
        }
        return 0;
    }
    assert(attributes.on && (attributes.level == 127 || attributes.level == 128));
    assert(attributes.mireds == 250);
    if (!strcmp(scenario, "different-id")) return 0;
    const uint8_t half = attributes.level;

    if (!strcmp(scenario, "power")) {
        const bool goals[] = {true, false, false, true, true};
        const unsigned expected[] = {0, 1, 1, 2, 2};
        for (size_t i = 0; i < sizeof(goals) / sizeof(goals[0]); ++i) {
            request(goals[i], half, 250);
            advance_ms(650);
            assert(attempts == expected[i]);
        }
        assert(packets[0].command == 1 && packets[1].command == 1);
    } else if (!strcmp(scenario, "slider")) {
        request(true, 10, 250);
        advance_ms(45);
        request(true, 76, 250); // The chandelier's 30% shortcut is unrelated.
        advance_ms(45);
        request(true, 254, 250);
        advance_ms(40);
        assert(!attempts);
        advance_ms(3500);
        check_max_with_loss(0, attempts);
        const unsigned last = attempts;
        request(true, 254, 250);
        advance_ms(650);
        assert(attempts == last);
        request(true, 1, 250);
        advance_ms(3500);
        check_sweep(last, attempts, 5);
    } else if (!strcmp(scenario, "repeat-max") || !strcmp(scenario, "repeat-min")) {
        const uint8_t endpoint = !strcmp(scenario, "repeat-max") ? 254 : 3;
        const uint8_t direction = endpoint == 254 ? 4 : 5;
        request(true, endpoint, 250);
        advance_ms(3500);
        check_sweep(0, attempts, direction);
        unsigned previous = attempts;
        request(true, endpoint, 250); // Same attribute, no explicit limit request.
        advance_ms(2500);
        assert(attempts == previous);
        repeat_limit(endpoint); // No ZCL callback at all.
        wait_for_attempts(previous + 5);
        repeat_limit(endpoint); // Already moving. Don't restart the series.
        request(true, endpoint, 250);
        advance_ms(4500);
        assert(!explicit_limit && attempts == 2 * previous);
        if (endpoint == 254) check_max_with_loss(previous, attempts);
        else check_sweep(previous, attempts, direction);
    } else if (!strcmp(scenario, "change-target")) {
        request(true, 254, 250);
        wait_for_attempts(5);
        for (unsigned i = 0; i < attempts; ++i) assert(packets[i].command == 4);
        unsigned previous = attempts;
        // The new goal must stop the previous direction before the next
        // radio tick, even though its own ZCL callbacks get coalesced.
        request(true, 3, 250);
        advance_ms(4200);
        check_sweep(previous, attempts, 5);
        assert(attributes.on && attributes.level == 3 && attributes.mireds == 250);
    } else if (!strcmp(scenario, "interrupt-off") || !strcmp(scenario, "repeat-off") ||
               !strcmp(scenario, "interrupt-puck")) {
        request(true, 254, 250);
        wait_for_attempts(4);
        if (strcmp(scenario, "interrupt-puck")) {
            request(false, 254, 250);
            if (!strcmp(scenario, "repeat-off")) {
                advance_ms(20);
                request(false, 254, 250); // Repeated OFF before the shadow update.
            }
            advance_ms(5000);
            assert(attempts == 5 && packets[4].command == 1 && !attributes.on);
            // An OFF snapshot includes the old 100% target. Turning the
            // lamp back on must not restart that interrupted request.
            request(true, attributes.level, attributes.mireds);
            advance_ms(3500);
            assert(attempts == 6 && packets[5].command == 1 && attributes.on);
        } else {
            advance_ms(5);
            receive_frame(PUCK, 1, 5, -1, false);
            advance_ms(5000);
            assert(attempts == 4 && attributes.on);
        }
    } else if (!strcmp(scenario, "interrupt-error")) {
        request(true, 254, 250);
        wait_for_attempts(4);
        fail_tx = true;
        wait_for_attempts(5);
        fail_tx = false;
        advance_ms(10000);
        assert(attempts == 5 && packets[4].command == 4 && listening);
    } else if (!strcmp(scenario, "temperature")) {
        request(true, half, LIGHT_MIN_MIREDS);
        advance_ms(650);
        assert(attempts >= 1 && attempts <= 2 && packets[attempts - 1].command == 2);
        for (unsigned i = 0; i < attempts; ++i)
            assert(packets[i].command == 2 || packets[i].command == 3);
        const unsigned last = attempts;
        request(true, half, LIGHT_MAX_MIREDS);
        advance_ms(650);
        assert(attempts == last + 1 && packets[last].command == 3);
        assert((int8_t)packets[last].option == -15);
    } else if (!strcmp(scenario, "relative")) {
        request(true, LIGHT_EVENING_LEVEL, 250);
        advance_ms(3500);
        // First unknown level is established from an end stop. 30% is
        // index 4 on the Xiaomi scale, never the chandelier night preset.
        assert(attempts > 4);
        check_sweep(0, attempts - 4, 5);
        for (unsigned i = attempts - 4; i < attempts; ++i) assert(packets[i].command == 4);
        unsigned last = attempts;
        request(true, 170, 250); // Index 10, so six individual steps.
        advance_ms(1500);
        assert(attempts == last + 6);
        for (unsigned i = last; i < attempts; ++i) assert(packets[i].command == 4);
        request(true, 171, 250); // Same physical level.
        advance_ms(650);
        assert(attempts == last + 6);
    } else if (!strcmp(scenario, "training") || !strcmp(scenario, "training-mid-sweep")) {
        if (!strcmp(scenario, "training-mid-sweep")) {
            request(true, 254, 250);
            wait_for_attempts(4);
        } else {
            request(false, half, 250); // Cancel a queued transition too.
        }
        const unsigned before = attempts;
        xiaomi_bridge_command(BAR_LISTEN);
        assert(xiaomi_session_active());
        xiaomi_bridge_command(BAR_TOGGLE);
        request(false, half, 250);
        advance_ms(650);
        assert(attempts == before && xiaomi_session_active());
        xiaomi_bridge_command(BAR_STOP);
        advance_ms(3500);
        assert(attempts == before && !xiaomi_session_active());
    } else if (!strcmp(scenario, "failure")) {
        fail_tx = true;
        request(false, half, 250);
        advance_ms(650);
        assert(attempts == 1 && packets[0].command == 1);
        fail_tx = false;
        advance_ms(15000);
        assert(attempts == 1);
    } else if (!strcmp(scenario, "remote")) {
        press(OTHER, 254, false);
        press(PUCK, 254, true);
        assert(attributes.on);
        press(PUCK, 255, false);
        assert(!attributes.on);
        press(PUCK, 255, false);
        assert(!attributes.on);
        press(PUCK, 0, false);
        assert(attributes.on);
        press(PUCK, 255, false); // Late copy from before the sequence wrap.
        assert(attributes.on);
        advance_ms(1100);
        press(PUCK, 255, false); // A restarted controller may reuse an old sequence.
        assert(!attributes.on);
        assert(!attempts);
    } else if (!strcmp(scenario, "wheel")) {
        receive_frame(PUCK, 1, 4, 3, false);
        uint8_t brighter = attributes.level;
        assert(brighter > half && attributes.on && attributes.mireds == 250);
        receive_frame(PUCK, 1, 4, 3, false);
        assert(attributes.level == brighter);
        receive_frame(PUCK, 2, 3, -2, false);
        assert(attributes.level == brighter && attributes.mireds > 250);
        receive_frame(PUCK, 3, 5, -15, false);
        assert(attributes.level == 1 && attributes.on);
        receive_frame(PUCK, 4, 2, 15, false);
        assert(attributes.mireds == LIGHT_MIN_MIREDS);
        advance_ms(700);
        assert(!attempts);
    } else if (!strcmp(scenario, "console")) {
        xiaomi_bridge_command(BAR_TOGGLE);
        advance_ms(700);
        assert(!attributes.on && attempts == 1 && packets[0].command == 1);
        request(false, half, 250);
        advance_ms(700);
        assert(attempts == 1 && listening);
        press(PUCK, 1, false);
        assert(attributes.on && attempts == 1);
    } else if (!strcmp(scenario, "sync")) {
        xiaomi_bridge_command(BAR_SYNC_OFF);
        advance_ms(700);
        assert(!attributes.on);
        request(false, half, 250);
        advance_ms(700);
        xiaomi_bridge_command(BAR_SYNC_ON);
        advance_ms(700);
        assert(attributes.on);
        request(true, half, 250);
        advance_ms(700);
        assert(!attempts);
    } else if (!strcmp(scenario, "store") || !strcmp(scenario, "defer")) {
        if (!strcmp(scenario, "defer")) {
            request(false, half, 250);
            advance_ms(800);
            request(false, 254, LIGHT_MAX_MIREDS);
            advance_ms(800);
            receive_frame(PUCK, 1, 5, -4, false);
            receive_frame(PUCK, 2, 2, 4, false);
            assert(!attributes.on && attributes.level == 254 && attributes.mireds == LIGHT_MAX_MIREDS);
        } else {
            request(true, 254, 250);
            advance_ms(3500);
            request(false, 254, 250);
        }
        advance_ms(12000);
        if (!strcmp(scenario, "defer")) assert(attempts == 1 && packets[0].command == 1);
        assert(has_state && state_commits && stored_id == PUCK);
        printf("NVS=%016" PRIx64 "\n", stored_state);
    } else {
        assert(false);
    }
}
