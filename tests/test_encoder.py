"""Offline byte-for-byte tests of the exact C encoder prepared for the firmware.

Requires cc and OpenSSL development headers. No ESP-IDF, radio or USB access.
"""
import ctypes
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.decode_lamp import decode

COMPONENT = ROOT / ".cache/esp-lampsmart-ble"

# Stand in for the ESP RNG and mbedTLS primitives. The production C code
# still chooses the key, plaintext, signature, CRC fields and packet layout.
HOST = r"""
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <arpa/inet.h>
#include <openssl/evp.h>

static uint16_t fixed_seed;
static uint32_t esp_random(void) { return fixed_seed; }
#define MBEDTLS_AES_ENCRYPT 1
typedef EVP_CIPHER_CTX *mbedtls_aes_context;
static void mbedtls_aes_init(mbedtls_aes_context *ctx) { *ctx = EVP_CIPHER_CTX_new(); }
static void mbedtls_aes_free(mbedtls_aes_context *ctx) { EVP_CIPHER_CTX_free(*ctx); }
static void mbedtls_aes_setkey_enc(mbedtls_aes_context *ctx, const uint8_t *key, int bits)
{
    if (bits != 128 || !EVP_EncryptInit_ex(*ctx, EVP_aes_128_ecb(), NULL, key, NULL)
        || !EVP_CIPHER_CTX_set_padding(*ctx, 0)) abort();
}
static void mbedtls_aes_crypt_ecb(mbedtls_aes_context *ctx, int mode, const uint8_t *in, uint8_t *out)
{
    int n = 0;
    if (mode != MBEDTLS_AES_ENCRYPT || !EVP_EncryptUpdate(*ctx, out, &n, in, 16) || n != 16)
        abort();
}
"""
QUEUE = r"""
typedef int esp_err_t;
enum { ESP_FAIL = -1, ESP_OK, ESP_ERR_INVALID_ARG, ESP_ERR_NOT_SUPPORTED,
       ESP_ERR_TIMEOUT, ESP_ERR_INVALID_STATE, pdTRUE = 1 };
#define ESP_LOGI(...) ((void)0)
#define xSemaphoreTake(...) pdTRUE
#define xSemaphoreGive(...) ((void)0)
static bool s_ble_ready = true;
static unsigned sends;
static int queue_result;
static uint8_t packet[31];
static esp_err_t lampsmart_send_adv_packet(uint8_t *data, size_t len, uint32_t duration)
{
    if (len != sizeof packet || duration != 800) abort();
    ++sends;
    memcpy(packet, data, len);
    return queue_result;
}
"""
WRAPPER = r"""
static const lampsmart_variant_t variants[] = { LAMPSMART_VARIANT_1A, LAMPSMART_VARIANT_1B,
                                               LAMPSMART_VARIANT_2, LAMPSMART_VARIANT_3 };
size_t encode(unsigned variant, unsigned cmd, uint8_t a, uint8_t b, uint8_t *out)
{
    lampsmart_packet_cmd_t input = {
        .variant = variants[variant], .identifier = 0xFEDCB987, .command = cmd,
        .arg0 = a, .arg1 = b, .tx_count = 0x7D,
    };
    fixed_seed = 0xC340;
    return lampsmart_build_packet(&input, out);
}

int first_number(unsigned variant, uint16_t entropy, uint8_t last)
{
    lampsmart_ble_ctx_t ctx = {
        .cfg = {.variant = variants[variant], .group_id = 0xFEDCB987, .tx_duration_ms = 800},
        .tx_count = last,
    };
    fixed_seed = entropy;
    queue_result = ESP_OK;
    if (lampsmart_ble_turn_on(&ctx) != ESP_OK) abort();
    return ctx.tx_count;
}

int night(unsigned variant, bool off, bool timeout, uint8_t *out)
{
    lampsmart_ble_ctx_t ctx = {
        .cfg = {.group_id = 0xFEDCB987, .reversed_channels = true, .tx_duration_ms = 800},
        .is_off = off, .tx_count = 0x7C,
    };
    if (variant < 4) ctx.cfg.variant = variants[variant];
    fixed_seed = 0xC340;
    sends = 0;
    queue_result = timeout ? ESP_ERR_TIMEOUT : ESP_OK;
    memset(packet, 0, sizeof packet);
    int rc = lampsmart_ble_night(variant < 4 ? &ctx : NULL);
    out[0] = sends;
    out[1] = ctx.is_off;
    memcpy(out + 2, packet, sizeof packet);
    return rc;
}
"""


def host_source(component):
    impl = (component / "src/lampsmart_ble.c").read_text()
    header = (component / "include/lampsmart_ble.h").read_text()

    def section(source, start, end):
        pos = source.index(start)
        return source[pos:source.index(end, pos)]

    return "\n".join((
        HOST,
        section(header, "typedef enum {", "/** @brief Default LampSmart controller"),
        section(impl, "#define LAMPSMART_CMD_PAIR", "#define BIT_RAW_CFG_DONE"),
        section(impl, "typedef struct {\n    lampsmart_ble_config_t cfg;", "static EventGroupHandle_t"),
        section(impl, "static lampsmart_ble_ctx_t *lampsmart_ctx", "static esp_ble_adv_params_t"),
        section(impl, "static const uint8_t s_xboxes", "static void lampsmart_gap_cb"),
        section(impl, "static uint16_t lampsmart_random_seed", "static void lampsmart_adv_task"),
        QUEUE,
        section(header, "esp_err_t lampsmart_ble_night(", ";") + ";",
        section(impl, "static esp_err_t lampsmart_send_command(", "esp_err_t lampsmart_ble_stack_init("),
        section(impl, "esp_err_t lampsmart_ble_turn_on(", "esp_err_t lampsmart_ble_turn_off("),
        WRAPPER,
    ))


# Independent reference frames calculated with the NicoIIT application layout
# (ha-ble-adv/custom_components/ble_adv/codecs/fanlamp.py, aa900ec). V3 uses
# AES-128-ECB key 40c37d0dbfe6426841992d0fb054bb16, input 80007d000187b9dcfe0021000000de67.
# Ciphertext 6641eec0f790ee0bd53052f10174437b gives signature bytes 66 41 before whitening.
GOLDEN = (
    ("lampsmart_pro_v1",  "0201191b0377f8b65f2b5e00fc31515c5b9573c2cb85fc48a137577c498b1e"),
    ("lampsmart_pro_vi1", "0201191b03f9084913f069254e3151ba3e79055f2d3b42719af6966adb2f4c"),
    ("lampsmart_pro_v2",  "0201191b03f0083080e5d8b1301fc889ba87428358d69bbd4752c040c31c9a"),
    ("lampsmart_pro_v3",  "0201191b03f0083080e5d8b1301fc889ba87428358d69bbd2113c040c36d56"),
)
# Synthetic V1A night body 23 87 b0 00 00 00 7d 00 9c 40 c3 40,
# independently checked with crc_hqx (initial values 0x3cbf and 0xa5be).
NIGHT = bytes.fromhex("0201191b0377f8b65f2b5e00fc31511c5b950824cb85fc48a137574d5c8b1e")


class TestFirmwareEncoder(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        lib = Path(temp.name) / "encoder.so"
        subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror", "-fPIC",
                        "-shared", "-x", "c", "-", "-lcrypto", "-o", str(lib)],
                       input=host_source(COMPONENT), text=True, check=True)
        host = ctypes.CDLL(str(lib))
        cls.encoder = host.encode
        cls.encoder.restype = ctypes.c_size_t
        buf = ctypes.POINTER(ctypes.c_ubyte)
        cls.encoder.argtypes = [ctypes.c_uint, ctypes.c_uint, ctypes.c_ubyte, ctypes.c_ubyte, buf]
        cls.first = host.first_number
        cls.first.argtypes = [ctypes.c_uint, ctypes.c_uint16, ctypes.c_uint8]
        cls.night = host.night
        cls.night.restype = ctypes.c_int
        cls.night.argtypes = [ctypes.c_uint, ctypes.c_bool, ctypes.c_bool, buf]

    def test_v1a_first_number_and_wrap(self):
        starts = {self.first(0, seed, 0) for seed in range(256)}
        self.assertEqual(starts, set(range(17, 209)))
        for v in range(4):
            self.assertEqual(self.first(v, 42, 255), 1)
            self.assertEqual(self.first(v, 42, 1), 2)
            if v:
                self.assertEqual(self.first(v, 42, 0), 1)

    def test_application_packets(self):
        for variant, (profile, expected) in enumerate(GOLDEN):
            for cmd in (0x10, 0x11, 0x21):
                with self.subTest(profile=profile, cmd=cmd):
                    buf = (ctypes.c_ubyte * 31)()
                    levels = [0xDE, 0x67] if cmd == 0x21 else [0, 0]
                    self.assertEqual(self.encoder(variant, cmd, *levels, buf), len(buf))
                    raw = bytes(buf)
                    if cmd == 0x21:
                        self.assertEqual(raw.hex(), expected)
                    packet = decode(raw)
                    self.assertIsNotNone(packet)
                    self.assertEqual(packet["profile"], profile)
                    self.assertEqual(packet["id"], 0xDCB087 if variant < 2 else 0xFEDCB987)
                    self.assertEqual((packet["cmd"], packet["index"], packet["tx"], packet["seed"]),
                                     (cmd, 0, 0x7D, 0xC340))
                    self.assertTrue(packet["crc_ok"])
                    self.assertEqual(raw[:5], bytes.fromhex("0201191b03"))
                    self.assertEqual(packet["args"], levels + [0] if variant < 2 else [0] + levels)

    def test_night_single_frame_and_queue_failure(self):
        packet = decode(NIGHT)
        self.assertEqual((packet["command"], packet["param"], packet["args"]), ("night", 0, [0, 0, 0]))
        for off in (False, True):
            for timeout in (False, True):
                with self.subTest(off=off, timeout=timeout):
                    buf = (ctypes.c_ubyte * 33)()
                    self.assertEqual(self.night(0, off, timeout, buf), 3 if timeout else 0)
                    self.assertEqual(buf[0], 1)
                    self.assertEqual(buf[1], off if timeout else False)
                    self.assertEqual(bytes(buf[2:]), NIGHT)

    def test_night_rejects_other_variants_and_null(self):
        for variant in (1, 2, 3, 4):
            buf = (ctypes.c_ubyte * 33)()
            self.assertEqual(self.night(variant, True, False, buf), 1 if variant == 4 else 2)
            self.assertEqual(buf[:2], [0, 1])

    def test_only_light_commands_allowed(self):
        for variant in range(len(GOLDEN)):
            for cmd in range(256):
                if cmd in (0x10, 0x11, 0x21) or (variant == 0 and cmd == 0x23):
                    continue
                buf = (ctypes.c_ubyte * 31)()
                self.assertEqual(self.encoder(variant, cmd, 0, 0, buf), 0, (variant, hex(cmd)))
            for a, b in ((1, 0), (0, 1), (255, 255)):
                buf = (ctypes.c_ubyte * 31)()
                self.assertEqual(self.encoder(variant, 0x23, a, b, buf), 0)
                self.assertEqual(bytes(buf), bytes(31))


if __name__ == "__main__":
    unittest.main()
