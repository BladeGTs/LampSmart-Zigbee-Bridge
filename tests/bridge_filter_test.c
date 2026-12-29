#include "bridge_filter.h"

#include <assert.h>
#include <stdio.h>

static void check_pending(const bridge_filter_t *f, light_state_t expected, int64_t deadline)
{
    assert(f->pending);
    assert(f->latest.on == expected.on);
    assert(f->latest.level == expected.level);
    assert(f->latest.mireds == expected.mireds);
    assert(f->send_at == deadline);
    assert(!bridge_due(f, deadline - 1));
    assert(bridge_due(f, deadline));
    assert(bridge_due(f, deadline + 1));
}

static void check_transitions(void)
{
    bridge_filter_t f = {0};
    light_state_t current = {true, 178, 312};
    const int ramps[][2] = {{87, 38}, {60, 152}, {128, 26}, {70, 254}};
    assert(!bridge_due(&f, 0));
    assert(!bridge_due(&f, 1000000));
    for (size_t r = 0; r < sizeof(ramps) / sizeof(ramps[0]); ++r) {
        int first = ramps[r][0], last = ramps[r][1];
        for (int i = 0; i < 10; ++i) {
            int64_t now = r * 2000000 + i * 50000;
            light_state_t input = {true, first + (last - first) * i / 9, 312};
            assert(!bridge_due(&f, now));
            bridge_offer(&f, input, current, now, BRIDGE_UNKNOWN);
            check_pending(&f, input, now + 200000);
        }
        assert(f.latest.level == last);
        current = f.latest;
        f.pending = false;
        assert(!bridge_due(&f, f.send_at));
    }
}

static void check_temperature_and_limit(void)
{
    bridge_filter_t f = {0};
    const light_state_t current = {true, 38, 312};
    for (int i = 0; i <= 20; ++i) {
        int64_t now = i * 50000;
        light_state_t input = {true, 38, 310 - i * 7};
        bridge_offer(&f, input, current, now, BRIDGE_UNKNOWN);
        check_pending(&f, input, now < 800000 ? now + 200000 : 1000000);
        assert(bridge_due(&f, now) == (i == 20));
    }
    f.pending = false;
    const int64_t later = INT64_C(5000000000);
    const light_state_t warm = {true, 38, 370};
    bridge_offer(&f, warm, current, later, BRIDGE_UNKNOWN);
    check_pending(&f, warm, later + 200000);
}

static void check_interrupt(void)
{
    bridge_filter_t f = {0};
    const light_state_t current = {true, 254, 312};
    for (int i = 0; i <= 18; ++i) {
        bridge_offer(&f, (light_state_t){true, 181 - 10 * i, 250}, current, i * 50000, BRIDGE_UNKNOWN);
    }
    check_pending(&f, (light_state_t){true, 1, 250}, 1000000);
    bridge_offer(&f, (light_state_t){false, 1, 153}, current, 925000, BRIDGE_UNKNOWN);
    check_pending(&f, (light_state_t){false, 254, 312}, 925000);

    // An ON arriving before OFF is consumed starts a fresh window.
    const light_state_t next = {true, 70, 250};
    bridge_offer(&f, next, current, 950000, BRIDGE_UNKNOWN);
    check_pending(&f, next, 1150000);
    assert(!bridge_due(&f, 1000000));
}

static void check_power_on(void)
{
    bridge_filter_t f = {0};
    const light_state_t off = {false, 152, 312};
    const light_state_t minimum = {true, 1, 312};
    bridge_offer(&f, minimum, off, 0, BRIDGE_UNKNOWN);
    check_pending(&f, (light_state_t){true, 152, 312}, 200000);
    assert(f.on_only);
    const light_state_t explicit_level = {true, 38, 312};
    bridge_offer(&f, explicit_level, off, 50000, BRIDGE_UNKNOWN);
    check_pending(&f, explicit_level, 250000);
    assert(!f.on_only);

    f.pending = false;
    bridge_offer(&f, minimum, explicit_level, 300000, BRIDGE_UNKNOWN);
    check_pending(&f, minimum, 500000);
    assert(!f.on_only);
}

static void check_remote_memory(void)
{
    const uint8_t on[] = {0x11, 0x37, 1};
    const uint8_t set[] = {0x01, 0x38, 4, 64, 5, 0};
    const uint8_t ct[] = {0x11, 0x39, 0x0a, 0xfa, 0, 3, 0};
    assert(bridge_zcl_intent(6, on, sizeof on) == BRIDGE_POWER);
    assert(bridge_zcl_intent(8, set, sizeof set) == BRIDGE_ADJUST);
    assert(bridge_zcl_intent(0x0300, ct, sizeof ct) == BRIDGE_ADJUST);
    for (size_t n = 0; n < sizeof set; n++)
        assert(bridge_zcl_intent(8, set, n) == BRIDGE_UNKNOWN);
    assert(bridge_zcl_intent(6, NULL, 3) == BRIDGE_UNKNOWN);
    assert(bridge_zcl_intent(6, (uint8_t[]){0x19, 0, 1}, 3) == BRIDGE_UNKNOWN);
    assert(bridge_zcl_intent(6, (uint8_t[]){0x10, 0, 1}, 3) == BRIDGE_UNKNOWN);
    assert(bridge_zcl_intent(6, (uint8_t[]){0x05, 0, 1}, 3) == BRIDGE_UNKNOWN);

    bridge_filter_t f = {0};
    const light_state_t off = {false, 64, 294};
    const light_state_t on_state = {true, 64, 294};
    // The light itself is in the remote's night mode. Do not send cached settings
    // even if the stack also restores level 254 while processing the ON.
    bridge_offer(&f, (light_state_t){true, 1, 294}, off, 0, BRIDGE_POWER);
    bridge_offer(&f, (light_state_t){true, 254, 294}, off, 50000, BRIDGE_UNKNOWN);
    check_pending(&f, on_state, 250000);
    assert(f.on_only);
    // An explicit request for even the previous level must override the remote.
    bridge_offer(&f, on_state, off, 100000, BRIDGE_ADJUST);
    assert(!f.on_only);
    bridge_offer(&f, on_state, off, 120000, BRIDGE_POWER);
    assert(!f.on_only);
    bridge_offer(&f, (light_state_t){true, 64, 250}, off, 150000, BRIDGE_ADJUST);
    check_pending(&f, (light_state_t){true, 64, 250}, 350000);
    assert(!f.on_only);
    bridge_offer(&f, off, on_state, 160000, BRIDGE_POWER);
    assert(!f.on_only && !f.latest.on && bridge_due(&f, 160000));
    bridge_offer(&f, on_state, on_state, 180000, BRIDGE_POWER);
    assert(f.on_only);
    f.pending = false;
    bridge_offer(&f, (light_state_t){true, 1, 294}, off, 400000, BRIDGE_ADJUST);
    assert(!f.on_only && f.latest.level == 1);
}

static void check_explicit_evening(void)
{
    uint8_t f[] = {0x11, 0x11, 4, 76, 5, 0};
    for (int cmd = 0; cmd < 256; ++cmd) {
        f[2] = cmd;
        for (int level = 0; level < 256; ++level) {
            f[3] = level;
            bool evening = (cmd == 0 || cmd == 4) && (level == 76 || level == 77);
            assert(bridge_evening_target(8, f, sizeof(f)) == (evening ? level : 0));
        }
    }
    f[2] = 4;
    f[3] = 76;
    assert(!bridge_evening_target(6, f, sizeof(f)));
    assert(!bridge_evening_target(8, NULL, 0));
    for (size_t n = 0; n < sizeof(f); ++n) assert(!bridge_evening_target(8, f, n));
}

int main(void)
{
    check_explicit_evening();
    check_transitions();
    check_temperature_and_limit();
    check_interrupt();
    check_power_on();
    check_remote_memory();
    puts("PASS: Zigbee transitions, OFF, ON-only, remote memory and explicit levels");
}
