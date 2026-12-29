#include "remote_packet.h"
#include <string.h>

static void append_crc(uint8_t *body, size_t len, uint16_t crc)
{
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)body[i] << 8;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
    }
    body[len] = crc >> 8;
    body[len + 1] = crc;
}

// Start the channel 37 whitening sequence just after each constant prefix.
static void encode(uint8_t *body, size_t len, uint8_t state)
{
    for (size_t i = 0; i < len; ++i) {
        uint8_t value = 0;
        for (int bit = 0; bit < 8; ++bit) {
            unsigned feedback = state >> 6;
            unsigned data = (body[i] >> (7 - bit)) & 1;
            value |= (data ^ feedback) << bit;
            state = ((state << 1) & 0x7f) ^ (feedback ? 0x11 : 0);
        }
        body[i] = value;
    }
}

void lamp_pair_frame(uint32_t group_id, uint16_t seed, uint8_t frame[31])
{
    seed %= 65525U; // Same range as the V1A encoder in the original pairing image.
    const uint8_t low = group_id;
    const uint8_t high = (group_id >> 8) & 0xf0;
    const uint8_t packet[31] = {
        2, 1, 0x19, 27, 3, 0x77, 0xf8, 0xb6, 0x5f, 0x2b, 0x5e, 0, 0xfc, 0x31, 0x51,
        0x28, low, high, low, high, 0x81, 1, 0,
        (uint8_t)((group_id >> 16) ^ seed), (uint8_t)seed, seed >> 8, (uint8_t)seed,
    };
    memcpy(frame, packet, sizeof(packet));
    append_crc(frame + 15, 12, (uint16_t)~seed);
    // Outer CRC includes the inner CRC and starts after the fixed address bytes.
    append_crc(frame + 15, 14, 0xa5be);
    encode(frame + 15, 16, 0x0c);
}

void remote_frames(uint32_t group_id, uint8_t counter, uint8_t seed,
                   uint8_t fixed[31], uint8_t addressed[30])
{
    // Manufacturer data (FF), unlike the normal lamp commands (03).
    static const uint8_t first[31] = {
        2, 1, 6, 27, 0xff, 0x77, 0xf8, 0xb6, 0x5f, 0x2b, 0x5e, 0, 0xfc, 0x31, 0x51,
        0x47, 0xff, 0xfe, 1, 1, 2, 0x64, 0x10,
    };
    memcpy(fixed, first, sizeof(first));
    append_crc(fixed + 15, 14, 0xa5be);
    encode(fixed + 15, 16, 0x0c);

    // Default remote groups A-D = 1,2,3,4. The counter is sign-extended in
    // the original format. This short frame has no extra 0xAA trailer.
    const uint8_t second[30] = {
        2, 1, 6, 26, 0xff, 0xf9, 8, 0x49, 0x13, 0xf0, 0x69, 0x25, 0x4e, 0x31, 0x51, 0xba,
        0x47, (uint8_t)group_id, (group_id >> 8) & 0xf0, 0x12, 0x34, 2, counter, 0,
        (uint8_t)(group_id >> 16) ^ seed, (counter & 0x80 ? 0xff : 0) ^ seed, 0, seed,
    };
    memcpy(addressed, second, sizeof(second));
    append_crc(addressed + 16, 12, (uint16_t)~seed);
    encode(addressed + 16, 14, 0x2b);
}

int remote_ack(const uint8_t *ad, size_t len, uint32_t group_id)
{
    if (!ad || len > 31) return REMOTE_NONE;
    if (len >= 3 && ad[0] == 2 && ad[1] == 1) {
        ad += 3;
        len -= 3;
    }
    if (len < 7 || ad[0] + 1U != len || ad[1] != 0xff) return REMOTE_NONE;
    if (ad[2] == 0xf0 && ad[4] == (uint8_t)group_id &&
        ad[5] == ((group_id >> 8) & 0xf0) && ad[6] == 2) return REMOTE_GROUP;
    if (ad[2] == 0xf1 && len >= 8 && ad[4] == 0x47 && ad[5] == 0xff &&
        ad[6] == 0xfe && ad[7] == 2) return REMOTE_GENERIC;
    return REMOTE_NONE;
}
