#pragma once

#include <stddef.h>
#include <stdint.h>

// Build one V1A lamp pairing frame, with group index 0 and counter 1.
void lamp_pair_frame(uint32_t group_id, uint16_t seed, uint8_t frame[31]);

// Only the two LampSmart 2.11 remote configuration frames, never arbitrary opcodes.
void remote_frames(uint32_t group_id, uint8_t counter, uint8_t seed,
                   uint8_t fixed[31], uint8_t addressed[30]);

enum { REMOTE_NONE, REMOTE_GENERIC, REMOTE_GROUP };
int remote_ack(const uint8_t *ad, size_t len, uint32_t group_id);
