#include "xiaomi_packet.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

// Synthetic remote. Reference CRC from Python binascii.crc_hqx(body, 0xfffe).
static const xiaomi_packet_t sample = {0xa14709, 0x92, 0x04, 0x01};
static const uint8_t tx[] = {
    0x53,0x39,0x14,0xdd,0x1c,0x49,0x34,0x12,0xa1,0x47,0x09,0xff,0x92,0x04,0x01,0xe2,0xd4,
};
// Drop the first five bits of tx, append five padding bits and an extra byte.
static const uint8_t rx[] = {
    0x67,0x22,0x9b,0xa3,0x89,0x26,0x82,0x54,0x28,0xe1,0x3f,0xf2,0x40,0x80,0x3c,0x5a,0x91,0xee,
};

static void check(const uint8_t *raw, size_t len, xiaomi_packet_t expected)
{
    xiaomi_packet_t result;
    assert(xiaomi_decode(raw, len, &result));
    assert(result.id == expected.id && result.counter == expected.counter);
    assert(result.command == expected.command && result.option == expected.option);
}

static void reject(const uint8_t *raw, size_t len)
{
    xiaomi_packet_t result = {1, 2, 3, 4};
    assert(!xiaomi_decode(raw, len, &result));
    assert(result.id == 1 && result.counter == 2 && result.command == 3 && result.option == 4);
}

int main(void)
{
    uint8_t buf[XIAOMI_PACKET_SIZE];
    assert(xiaomi_encode(&sample, buf));
    assert(memcmp(buf, tx, sizeof(tx)) == 0);
    check(tx, sizeof(tx), sample);
    check(rx, sizeof(rx), sample);
    check(rx, sizeof(buf), sample);

    // Every bit belonging to the transmitted frame matters, including the CRC.
    for (size_t i = 0; i < 8 * sizeof(buf); ++i) {
        memcpy(buf, tx, sizeof(buf));
        buf[i / 8] ^= 0x80 >> (i % 8);
        reject(buf, sizeof(buf));
        memcpy(buf, rx, sizeof(buf));
        buf[i / 8] ^= 0x80 >> (i % 8);
        if (i < 8 * sizeof(buf) - 5) reject(buf, sizeof(buf));
        else check(buf, sizeof(buf), sample);
    }

    // Valid CRC but invalid separator or unrecognised command.
    memcpy(buf, tx, sizeof(buf));
    buf[11] = 0xfe; buf[15] = 0x94; buf[16] = 0x60;
    reject(buf, sizeof(buf));
    buf[11] = 0xff; buf[13] = 8; buf[15] = 0xa7; buf[16] = 0xb9;
    reject(buf, sizeof(buf));
    reject(NULL, sizeof(buf));
    for (size_t len = 0; len < sizeof(buf); ++len) reject(tx, len);
    reject(rx, sizeof(rx) + 1);
    assert(!xiaomi_decode(tx, sizeof(tx), NULL));
    assert(!xiaomi_encode(NULL, buf) && !xiaomi_encode(&sample, NULL));
    assert(!xiaomi_encode(&(xiaomi_packet_t){0x1000000, 0, 1, 0}, buf));
    assert(!xiaomi_encode(&(xiaomi_packet_t){1, 0, 0, 0}, buf));
    assert(!xiaomi_encode(&(xiaomi_packet_t){1, 0, 8, 0}, buf));

    for (unsigned n = 0; n < 256; ++n) {
        xiaomi_packet_t p = {0x010101U * n, n, 1 + n % 7, 255 - n};
        assert(xiaomi_encode(&p, buf));
        for (unsigned shift = 0; shift < 8; ++shift) {
            uint8_t raw[sizeof(buf)];
            for (size_t i = 0; i < sizeof(raw); ++i) {
                uint8_t next = i + 1 < sizeof(raw) ? buf[i + 1] : 0xaa;
                raw[i] = (buf[i] << shift) | (next >> (8 - shift));
            }
            check(raw, sizeof(raw), p);
        }
    }
    puts("PASS: Xiaomi MJGJD01YL frames, CRC, RX alignment and input validation");
}
