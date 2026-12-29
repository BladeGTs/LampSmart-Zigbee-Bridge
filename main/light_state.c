#include "light_state.h"

#define MIRED_RANGE (LIGHT_MAX_MIREDS - LIGHT_MIN_MIREDS)
#define LEVEL_STEP 25
#define MIRED_STEP ((MIRED_RANGE + 5) / 10)

static uint32_t rounded_div(uint32_t value, uint32_t divisor)
{
    return (value + divisor / 2) / divisor;
}

light_state_t light_state_preset(light_state_t state, action_t action)
{
    int level = state.level;
    int mireds = state.mireds;
    switch (action) {
    case CMD_NIGHT:
        // The hub shows the voice shortcut. Neither the moon command nor
        // the fallback is a measurement of the actual light output.
        level = LIGHT_EVENING_LEVEL;
        mireds = LIGHT_EVENING_MIREDS;
        break;
    case CMD_TEMP_CYCLE:
        // Advance from the nearest preset, preferring the cooler one on a tie.
        if (mireds <= (LIGHT_MIN_MIREDS + LIGHT_DEFAULT_MIREDS) / 2)
            mireds = LIGHT_DEFAULT_MIREDS;
        else if (mireds <= (LIGHT_DEFAULT_MIREDS + LIGHT_MAX_MIREDS) / 2)
            mireds = LIGHT_MAX_MIREDS;
        else
            mireds = LIGHT_MIN_MIREDS;
        break;
    case CMD_HALF_FULL:
        level = level == 127 ? 254 : 127;
        break;
    case CMD_BRIGHTER: level += LEVEL_STEP; break;
    case CMD_DIMMER:   level -= LEVEL_STEP; break;
    case CMD_WARMER:   mireds += MIRED_STEP; break;
    case CMD_COOLER:   mireds -= MIRED_STEP; break;
    default: return state;
    }

    if (level < 1) level = 1;
    if (level > 254) level = 254;
    if (mireds < LIGHT_MIN_MIREDS) mireds = LIGHT_MIN_MIREDS;
    if (mireds > LIGHT_MAX_MIREDS) mireds = LIGHT_MAX_MIREDS;
    return (light_state_t){true, level, mireds};
}

void light_state_levels(light_state_t state, uint8_t *cold, uint8_t *warm)
{
    if (!state.on || state.level == 0) {
        *cold = 0;
        *warm = 0;
        return;
    }

    uint32_t level = state.level > 254 ? 254 : state.level;
    uint32_t mireds = state.mireds;
    if (mireds < LIGHT_MIN_MIREDS) mireds = LIGHT_MIN_MIREDS;
    if (mireds > LIGHT_MAX_MIREDS) mireds = LIGHT_MAX_MIREDS;

    // Round one channel and assign the remainder to keep total brightness constant.
    uint32_t total = rounded_div(level * 255, 254);
    *warm = rounded_div(total * (mireds - LIGHT_MIN_MIREDS), MIRED_RANGE);
    *cold = total - *warm;
}

light_state_t light_state_from_channels(uint8_t cold, uint8_t warm, light_state_t previous)
{
    uint32_t total = (uint32_t)cold + warm;
    if (total == 0) {
        previous.on = false;
        return previous;
    }

    // Some remotes drive both channels to 255. Keep their ratio even at saturation.
    return (light_state_t){
        .on = true,
        .level = total >= 255 ? 254 : rounded_div(total * 254, 255),
        .mireds = LIGHT_MIN_MIREDS + rounded_div((uint32_t)warm * MIRED_RANGE, total),
    };
}
