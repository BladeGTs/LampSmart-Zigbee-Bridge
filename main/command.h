#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CMD_INVALID, CMD_HELP, CMD_STATUS, CMD_VARIANT, CMD_SWAP,
    CMD_ON, CMD_OFF, CMD_LEVELS, CMD_JOIN, CMD_REMOTE_MODE, CMD_REMOTE_LISTEN,
    CMD_NIGHT, CMD_USE_MOON, CMD_USE_MIX, CMD_TEMP_CYCLE, CMD_HALF_FULL,
    CMD_BRIGHTER, CMD_DIMMER, CMD_WARMER, CMD_COOLER, CMD_BAR, CMD_ANNOUNCE,
} action_t;

typedef enum {
    BAR_INVALID, BAR_CHECK, BAR_STATUS, BAR_LISTEN, BAR_STOP, BAR_SAVE,
    BAR_BRIGHTER, BAR_DIMMER, BAR_WARMER, BAR_COOLER, BAR_TOGGLE,
    BAR_SYNC_ON, BAR_SYNC_OFF,
} bar_action_t;

typedef struct {
    action_t action;
    uint8_t variant;
    uint8_t cold;
    uint8_t warm;
    bar_action_t bar;
} command_t;

typedef struct {
    char text[64];
    size_t len;
    bool invalid;
} line_t;

extern const char *const variant_names[4];

// A command is produced only at the end of a complete, nonempty line.
bool read_command(line_t *line, uint8_t byte, command_t *cmd);
