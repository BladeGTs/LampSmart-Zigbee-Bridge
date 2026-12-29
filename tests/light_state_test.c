#include "light_state.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void check_levels(light_state_t state, int expected_cold, int expected_warm)
{
    uint8_t cold = 99, warm = 77;
    light_state_levels(state, &cold, &warm);
    assert(cold == expected_cold && warm == expected_warm);
}

static void check_preset(light_state_t input, action_t action, int level, int mireds)
{
    light_state_t result = light_state_preset(input, action);
    assert(result.on && result.level == level && result.mireds == mireds);
}

static void check_presets(void)
{
    const light_state_t off = {false, 34, 247};
    check_preset(off, CMD_NIGHT, 76, 262);
    check_preset(off, CMD_BRIGHTER, 59, 247);
    check_preset(off, CMD_DIMMER, 9, 247);
    check_preset(off, CMD_WARMER, 34, 269);
    check_preset(off, CMD_COOLER, 34, 225);
    check_preset(off, CMD_HALF_FULL, 127, 247);
    check_preset(off, CMD_TEMP_CYCLE, 34, 370);
    light_state_t unchanged = light_state_preset(off, CMD_INVALID);
    assert(!unchanged.on && unchanged.level == off.level && unchanged.mireds == off.mireds);

    for (int level = 1; level <= 254; ++level) {
        light_state_t input = {true, level, 271};
        check_preset(input, CMD_BRIGHTER, level > 229 ? 254 : level + 25, 271);
        check_preset(input, CMD_DIMMER, level <= 25 ? 1 : level - 25, 271);
        check_preset(input, CMD_HALF_FULL, level == 127 ? 254 : 127, 271);
    }
    for (int m = 153; m <= 370; ++m) {
        light_state_t input = {true, 1, m};
        check_preset(input, CMD_WARMER, 1, m > 348 ? 370 : m + 22);
        check_preset(input, CMD_COOLER, 1, m < 175 ? 153 : m - 22);
        int next = m <= 201 ? 250 : m <= 310 ? 370 : 153;
        check_preset(input, CMD_TEMP_CYCLE, 1, next);
    }
    check_preset((light_state_t){false, 0, 153}, CMD_DIMMER, 1, 153);
    check_preset((light_state_t){false, 255, UINT16_MAX}, CMD_WARMER, 254, 370);
}

int main(void)
{
    check_presets();
    const light_state_t initial = {true, LIGHT_DEFAULT_LEVEL, LIGHT_DEFAULT_MIREDS};
    check_levels(initial, 99, 80);
    check_levels((light_state_t){false, 254, 153}, 0, 0);
    check_levels((light_state_t){true, 0, 370}, 0, 0);
    check_levels((light_state_t){true, 1, 153}, 1, 0);
    check_levels((light_state_t){true, 254, 370}, 0, 255);
    check_levels((light_state_t){true, 255, 0}, 255, 0);
    check_levels((light_state_t){true, 255, UINT16_MAX}, 0, 255);

    light_state_t off = light_state_from_channels(0, 0, initial);
    assert(!off.on && off.level == initial.level && off.mireds == initial.mireds);
    off.on = true;
    check_levels(off, 99, 80);

    for (int level = 1; level <= 254; ++level) {
        int last_warm = 0;
        for (int m = 153; m <= 370; ++m) {
            uint8_t cold, warm;
            light_state_levels((light_state_t){true, level, m}, &cold, &warm);
            int total = cold + warm;
            assert(abs(total * 254 - level * 255) <= 127);
            assert(warm >= last_warm && abs(warm * 217 - (m - 153) * total) <= 108);
            last_warm = warm;
            light_state_t back = light_state_from_channels(cold, warm, initial);
            assert(back.on && back.level == level);
        }
    }
    for (int cold = 0; cold <= 255; ++cold) {
        for (int warm = 0; warm <= 255; ++warm) {
            int total = cold + warm;
            if (!total) continue;
            light_state_t s = light_state_from_channels(cold, warm, (light_state_t){0});
            assert(s.on && s.level >= 1 && s.level <= 254);
            assert(s.mireds >= 153 && s.mireds <= 370);
            assert(abs((s.mireds - 153) * total - 217 * warm) * 2 <= total);
            assert(total >= 255 ? s.level == 254 : abs(s.level * 255 - total * 254) <= 127);
        }
    }
    puts("PASS: 55372 Zigbee settings and 65536 LampSmart channel pairs");
}
