#pragma once

#include <stdbool.h>
#include <stdint.h>

// SESSION_LAMP is selected only by the physical button. Both transmitting
// modes require a second, fresh BOOT tap after the one-shot restart.
typedef enum { SESSION_LISTEN, SESSION_REMOTE, SESSION_LAMP } session_t;
void remote_prepare(session_t session);
void remote_check_boot(bool v1a, uint32_t group_id, bool controls_ready);
