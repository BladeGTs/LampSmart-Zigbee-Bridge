#include "lamp_ad.h"

// Accept only a single matching lighting payload, optionally preceded by Flags.
// Do not pass names, addresses, scan responses or other AD fields to the console.
bool is_lamp_ad(const uint8_t *ad, size_t len)
{
    if (!ad || len > 31) return false;
    if (len >= 3 && ad[0] == 2 && ad[1] == 1) {
        ad += 3;
        len -= 3;
    }
    if (len < 20 || ad[0] + 1U != len) return false;
    const uint8_t *p = ad + 2;
    if (ad[1] == 0x03 || ad[1] == 0x16) {
        return len == 28 && ((p[0] == 0x77 && p[1] == 0xf8) ||
                            (p[0] == 0xf9 && p[1] == 0x08 && p[2] == 0x49) ||
                            (p[0] == 0xf0 && p[1] == 0x08));
    }
    if (ad[1] != 0xff) return false;
    return (p[0] == 0xf0 && p[1] == 0xff) ||
           ((p[0] == 0x62 || p[0] == 0x56 || p[0] == 0x55) &&
            p[1] == 0x55 && p[2] == 0x18 && p[3] == 0x87 && p[4] == 0x52);
}
