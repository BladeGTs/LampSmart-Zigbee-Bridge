#include "command.h"
#include <string.h>

const char *const variant_names[4] = {"v3", "v2", "v1a", "v1b"};

static bool percent(const char *text, unsigned *out)
{
    if (!text || !*text) return false;
    unsigned value = 0;
    for (; *text; text++) {
        if (*text < '0' || *text > '9') return false;
        value = value * 10 + (*text - '0');
        if (value > 100) return false;
    }
    *out = value;
    return true;
}

static command_t parse(char *text)
{
    command_t cmd = {0};
    char *save = NULL;
    char *verb = strtok_r(text, " \t", &save);
    if (!verb) return cmd;
    char *arg = strtok_r(NULL, " \t", &save);
    if (!strcmp(verb, "bar")) {
        if (arg && !strcmp(arg, "sync")) {
            char *state = strtok_r(NULL, " \t", &save);
            if (!state || strtok_r(NULL, " \t", &save)) return cmd;
            if (!strcmp(state, "on")) return (command_t){.action = CMD_BAR, .bar = BAR_SYNC_ON};
            if (!strcmp(state, "off")) return (command_t){.action = CMD_BAR, .bar = BAR_SYNC_OFF};
            return cmd;
        }
        static const struct { const char *name; bar_action_t action; } actions[] = {
            {"check", BAR_CHECK}, {"status", BAR_STATUS}, {"listen", BAR_LISTEN},
            {"stop", BAR_STOP}, {"save", BAR_SAVE}, {"toggle", BAR_TOGGLE},
            {"brighter", BAR_BRIGHTER}, {"dimmer", BAR_DIMMER},
            {"warmer", BAR_WARMER}, {"cooler", BAR_COOLER},
        };
        if (!arg || strtok_r(NULL, " \t", &save)) return cmd;
        for (size_t i = 0; i < sizeof(actions) / sizeof(*actions); ++i) {
            if (!strcmp(arg, actions[i].name))
                return (command_t){.action = CMD_BAR, .bar = actions[i].action};
        }
    } else if (!strcmp(verb, "light")) {
        unsigned brightness, warmth;
        if (!percent(arg, &brightness) ||
            !percent(strtok_r(NULL, " \t", &save), &warmth) ||
            strtok_r(NULL, " \t", &save)) return cmd;
        unsigned total = (brightness * 255 + 50) / 100;
        cmd.warm = (total * warmth + 50) / 100;
        cmd.cold = total - cmd.warm;
        cmd.action = total ? CMD_LEVELS : CMD_OFF;
    } else if (!arg) {
        if (!strcmp(verb, "help")) cmd.action = CMD_HELP;
        else if (!strcmp(verb, "status")) cmd.action = CMD_STATUS;
        else if (!strcmp(verb, "join")) cmd.action = CMD_JOIN;
        else if (!strcmp(verb, "announce")) cmd.action = CMD_ANNOUNCE;
        else if (!strcmp(verb, "remote-mode")) cmd.action = CMD_REMOTE_MODE;
        else if (!strcmp(verb, "remote-listen")) cmd.action = CMD_REMOTE_LISTEN;
        else if (!strcmp(verb, "on")) cmd.action = CMD_ON;
        else if (!strcmp(verb, "off")) cmd.action = CMD_OFF;
        else if (!strcmp(verb, "night") || !strcmp(verb, "evening")) cmd.action = CMD_NIGHT;
        else if (!strcmp(verb, "use-moon")) cmd.action = CMD_USE_MOON;
        else if (!strcmp(verb, "use-mix")) cmd.action = CMD_USE_MIX;
        else if (!strcmp(verb, "temp")) cmd.action = CMD_TEMP_CYCLE;
        else if (!strcmp(verb, "half")) cmd.action = CMD_HALF_FULL;
        else if (!strcmp(verb, "brighter")) cmd.action = CMD_BRIGHTER;
        else if (!strcmp(verb, "dimmer")) cmd.action = CMD_DIMMER;
        else if (!strcmp(verb, "warmer")) cmd.action = CMD_WARMER;
        else if (!strcmp(verb, "cooler")) cmd.action = CMD_COOLER;
        else if (!strcmp(verb, "swap")) cmd.action = CMD_SWAP;
        else {
            for (unsigned i = 0; i < 4; i++) {
                if (!strcmp(verb, variant_names[i])) {
                    cmd.action = CMD_VARIANT;
                    cmd.variant = i;
                    break;
                }
            }
        }
    }
    return cmd;
}

bool read_command(line_t *line, uint8_t byte, command_t *cmd)
{
    if (byte == '\r' || byte == '\n') {
        if (line->len == 0 && !line->invalid) return false;
        line->text[line->len] = '\0';
        *cmd = line->invalid ? (command_t){0} : parse(line->text);
        *line = (line_t){0};
        return true;
    }
    if (byte == 8 || byte == 127) {
        if (line->len) line->len--;
    } else if ((byte < ' ' && byte != '\t') || byte > 126 ||
               line->len >= sizeof(line->text) - 1) {
        // Never interpret the tail of a damaged or oversized line as a command.
        line->invalid = true;
    } else {
        line->text[line->len++] = (char)byte;
    }
    return false;
}
