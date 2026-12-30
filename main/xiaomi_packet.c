#include "xiaomi_packet.h"
#include <string.h>

// MJGJD01YL wire format: https://github.com/lamperez/xiaomi-lightbar-nrf24
static const uint8_t prefix[] = {0x53, 0x39, 0x14, 0xdd, 0x1c, 0x49, 0x34, 0x12};

static uint16_t checksum(const uint8_t *frame)
{
    uint16_t crc = 0xfffe;
    for (size_t i = 0; i < XIAOMI_PACKET_SIZE - 2; ++i) {
        crc ^= (uint16_t)frame[i] << 8;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
    }
    return crc;
}

static bool supported(uint8_t command)
{
    return command >= 1 && command <= 7;
}

bool xiaomi_encode(const xiaomi_packet_t *packet, uint8_t out[XIAOMI_PACKET_SIZE])
{
    if (!packet || !out || packet->id > 0xffffff || !supported(packet->command)) return false;
    memcpy(out, prefix, sizeof(prefix));
    out[8] = packet->id >> 16;
    out[9] = packet->id >> 8;
    out[10] = packet->id;
    out[11] = 0xff;
    out[12] = packet->counter;
    out[13] = packet->command;
    out[14] = packet->option;
    const uint16_t crc = checksum(out);
    out[15] = crc >> 8;
    out[16] = crc;
    return true;
}

bool xiaomi_decode(const uint8_t *raw, size_t len, xiaomi_packet_t *out)
{
    if (!raw || !out || (len != XIAOMI_PACKET_SIZE && len != XIAOMI_PACKET_SIZE + 1)) return false;

    // The address matcher can consume the start of the fixed prefix (usually
    // five bits). Restore only these known bits, then check every remaining
    // prefix bit and the CRC. Any trailing radio padding is outside the frame.
    uint8_t frame[XIAOMI_PACKET_SIZE];
    for (unsigned lost = 0; lost < 8; ++lost) {
        uint16_t window = prefix[0] >> (8 - lost);
        size_t i;
        for (i = 0; i < sizeof(frame); ++i) {
            window = (window << 8) | raw[i];
            frame[i] = window >> lost;
            if (i < sizeof(prefix) && frame[i] != prefix[i]) break;
        }
        if (i != sizeof(frame) || frame[11] != 0xff || !supported(frame[13])) continue;
        if (checksum(frame) != ((uint16_t)frame[15] << 8 | frame[16])) continue;
        *out = (xiaomi_packet_t){
            .id = (uint32_t)frame[8] << 16 | (uint32_t)frame[9] << 8 | frame[10],
            .counter = frame[12], .command = frame[13], .option = frame[14],
        };
        return true;
    }
    return false;
}
