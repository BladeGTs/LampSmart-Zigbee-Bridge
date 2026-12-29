#include "command.h"
#include "lamp_ad.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static command_t parse_line(const char *text)
{
    line_t line = {0};
    command_t cmd;
    while (*text) assert(!read_command(&line, *text++, &cmd));
    assert(read_command(&line, '\r', &cmd));
    assert(!read_command(&line, '\n', &cmd));
    return cmd;
}

int main(void)
{
    assert(parse_line("pair").action == CMD_INVALID);
    assert(parse_line("  pair  ").action == CMD_INVALID);
    assert(parse_line("on").action == CMD_ON);
    assert(parse_line("off").action == CMD_OFF);
    const struct { const char *verb; action_t action; } presets[] = {
        {"night", CMD_NIGHT}, {"temp", CMD_TEMP_CYCLE}, {"half", CMD_HALF_FULL},
        {"evening", CMD_NIGHT}, {"use-moon", CMD_USE_MOON}, {"use-mix", CMD_USE_MIX},
        {"brighter", CMD_BRIGHTER}, {"dimmer", CMD_DIMMER},
        {"warmer", CMD_WARMER}, {"cooler", CMD_COOLER},
    };
    for (size_t i = 0; i < sizeof(presets) / sizeof(*presets); ++i) {
        char input[32];
        assert(parse_line(presets[i].verb).action == presets[i].action);
        snprintf(input, sizeof(input), "%s 1", presets[i].verb);
        assert(parse_line(input).action == CMD_INVALID);
    }
    assert(parse_line("help").action == CMD_HELP);
    assert(parse_line("join").action == CMD_JOIN);
    assert(parse_line("join now").action == CMD_INVALID);
    assert(parse_line("remote-mode").action == CMD_REMOTE_MODE);
    assert(parse_line("remote-mode now").action == CMD_INVALID);
    assert(parse_line("remote-listen").action == CMD_REMOTE_LISTEN);
    assert(parse_line("remote-listen sync").action == CMD_INVALID);
    assert(parse_line("remote-sync").action == CMD_INVALID);
    assert(parse_line("listen").action == CMD_INVALID);
    assert(parse_line("stop").action == CMD_INVALID);
    assert(parse_line("listen pair").action == CMD_INVALID);
    uint8_t sample[31] = {2,1,0x19,27,3,0x77,0xf8};
    assert(is_lamp_ad(sample, 31));
    assert(!is_lamp_ad(sample, 30));
    sample[4] = 9; // local name, not a lamp packet
    assert(!is_lamp_ad(sample, 31));
    uint8_t remote[31] = {30,0xff,0x62,0x55,0x18,0x87,0x52};
    assert(is_lamp_ad(remote, 31));
    remote[2] = 0x4c;
    assert(!is_lamp_ad(remote, 31));
    assert(!is_lamp_ad(NULL, 0));
    assert(parse_line("status").action == CMD_STATUS);
    assert(parse_line("swap").action == CMD_SWAP);
    for (unsigned i = 0; i < 4; i++) {
        command_t cmd = parse_line(variant_names[i]);
        assert(cmd.action == CMD_VARIANT && cmd.variant == i);
    }
    const char *bad[] = {
        "light 101 0", "light -1 0", "light 25 101", "light 25", "light 25 50 0",
        "light 50.0 0", "pair now", "xpair", "off on", "v4", "unpair", "  ",
        "                                                                        on"
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++)
        assert(parse_line(bad[i]).action == CMD_INVALID);
    assert(parse_line("light 0 0").action == CMD_OFF);
    assert(parse_line("light 100 0").cold == 255);
    assert(parse_line("light 100 100").warm == 255);
    assert(parse_line("light 30 100").warm == 77);
    for (int b = 1; b <= 100; b++) {
        for (int w = 0; w <= 100; w++) {
            char input[32];
            snprintf(input, sizeof(input), "light %d %d", b, w);
            command_t cmd = parse_line(input);
            assert(cmd.action == CMD_LEVELS);
            assert(cmd.cold + cmd.warm == (b * 255 + 50) / 100);
        }
    }
    puts("PASS: serial commands and 10100 brightness/temperature combinations");
}
