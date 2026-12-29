#pragma once

#include <stdbool.h>
#include <stddef.h>

// The Zigbee task owns commissioning, the watchdog and all SDK callbacks.
bool zb_network_joined(void);
bool zb_network_started(void);
void zb_network_failed(void);
void zb_network_rx(int lqi);

// Only the main task can restart a quiet bridge, outside Zigbee callbacks.
void zb_network_maintenance(void);
void zb_network_diagnostics(char *buffer, size_t size);
