#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { XIAOMI_PACKET_SIZE = 17 };

typedef struct {
    uint32_t id;  // 24-bit remote ID
    uint8_t counter;
    uint8_t command;
    uint8_t option;  // Signed step for rotary commands, in wire representation
} xiaomi_packet_t;

// TX payload for a five-byte 0x55 address. Reuse it for the entire burst.
bool xiaomi_encode(const xiaomi_packet_t *packet, uint8_t out[XIAOMI_PACKET_SIZE]);

// Aligned frame or a 17/18-byte RX FIFO entry from a five-byte 0xAA pipe.
// On failure the output is unchanged.
bool xiaomi_decode(const uint8_t *raw, size_t len, xiaomi_packet_t *out);
