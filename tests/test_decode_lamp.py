"""Offline vectors from NicoIIT/ha-ble-adv tests/codecs/test_fanlamp.py
at aa900ec303760c15b0fa2b9b0ff83c4f16897a34, with length/type/flags added.
"""
import unittest
from scripts.decode_lamp import decode

VECTORS = {
    # original source line: raw advertisement
    13: "0201191bfff0ffb65f2b5e00fc3151d07e990824cb3bfc31a3f455e8cfa752",
    28: "0201191bfff0ffb65f2b5e00fc3151942b998824cbbbfc71a3f45568cfa919",
    49: "0201191b0377f8b65f2b5e00fc315150fed208240a73fc0866f49014afb4e5",
    50: "0201191b0377f8b65f2b5e00fc3151ccfed24c2e0a33fc7e10f4e6c01c7b74",
    52: "0201191b03f0081080b852e122c6f2d3a7677ca49f67f6b6a2228b532b016b",
    53: "0201191b03f0082080b852e122c6f2d3a7677ca49f67f6b6b7418b532be959",
    57: "0201191b0377f8b65f2b5e00fc3151ccaf921d2e4a1bfceca1f4573e640458",
    58: "0201191b03f0083082363cfd5a1b3ea5751a7d770f9180ff0c8fc6532b8cca",
    59: "0201191b03f9084913f069254e3151baae250299c1ba7c7194845518caec4c",
    62: "1eff6255188752b65f2b5e00fc3151cc3d958f29cb56bac81ae16c737e6057",
    63: "1eff6255188752b65f2b5e00fc3151503d950824cb3bfcae7c880acb896057",
    64: "0201021b16f0081000ea448a9e16719dab3fd03a701eabbb7f86418dbee957",
}


class TestDecodeLamp(unittest.TestCase):
    def test_device_commands(self):
        for line, profile, name, ident, index, tx in (
            (13, "fanlamp_pro_v1/r0", "on", 0x8023, 0, 0),
            (49, "fanlamp_pro_v1", "off", 0x3D5022, 2, 18),
            (50, "fanlamp_pro_v1", "pair", 0x3D5022, 2, 16),
            (52, "fanlamp_pro_v2", "on", 0xD2135C22, 2, 38),
            (53, "fanlamp_pro_v3", "on", 0xD2135C22, 2, 38),
            (57, "lampsmart_pro_v1", "pair", 0xF950A8, 0, 4),
            (58, "lampsmart_pro_v3", "pair", 0x2CCC5FA8, 0, 21),
            (59, "lampsmart_pro_vi1", "pair", 0xE250BD, 0, 1),
            (62, "lampsmart_pro_v1/r1", "pair", 0x01B0E1, 0, 182),
            (63, "lampsmart_pro_v1/r1", "off", 0x01B0E1, 0, 0),
            (64, "lampsmart_pro_v3/r", "pair", 0x01FB1E1B, 0, 83),
        ):
            with self.subTest(line=line):
                pkt = decode(bytes.fromhex(VECTORS[line]))
                self.assertIsNotNone(pkt)
                self.assertEqual((pkt["profile"], pkt["command"], pkt["id"], pkt["index"], pkt["tx"]),
                                 (profile, name, ident, index, tx))
                self.assertTrue(pkt["crc_ok"])

    def test_legacy_qb4(self):
        # Synthetic CWW 75/25, group 0x12033, index 1, counter 9.
        for profile, vector in (
            ("other_v1a", "0201021b0377f8b65f2b5e00fc31515c761cdabccbabfc5f8df1fb0851899d"),
            ("other_v1b", "0201021b16f9084913f069254e3151ba3e548cf6533b6c718dda50c6af374c"),
            ("other_v1b", "0201021b03f9084913f069254e3151ba3e548cf6533b6c718dda50c6af374c"),
        ):
            pkt = decode(bytes.fromhex(vector))
            self.assertEqual((pkt["profile"], pkt["id"], pkt["index"], pkt["tx"]),
                             (profile, 0x12033, 1, 9))
            self.assertEqual((pkt["command"], pkt["args"]), ("light", [75, 25, 0]))

    def test_no_crc_format_never_claims_verified(self):
        pkt = decode(bytes.fromhex(VECTORS[28]))
        self.assertIsNone(pkt["crc_ok"])
        self.assertEqual(pkt["profile"], "fanlamp_pro_v1/r1")

    def test_truncation_and_corruption(self):
        for line, vector in VECTORS.items():
            raw = bytes.fromhex(vector)
            with self.subTest(line=line):
                for i in range(len(raw)):
                    self.assertIsNone(decode(raw[:i]))
                for i in (-1, -6):
                    bad = bytearray(raw)
                    bad[i] ^= 0x04
                    self.assertIsNone(decode(bytes(bad)))

    def test_ad_framing(self):
        v1 = bytes.fromhex(VECTORS[57])
        self.assertIsNone(decode(b"\x02\x01\x06"))
        self.assertIsNone(decode(v1 + v1))
        self.assertIsNone(decode(v1 + b"\x06\x09x"))
        self.assertEqual(decode(v1 + b"\x00\x00"), decode(v1))
        self.assertEqual(decode(v1[3:])["flags"], None)
        self.assertEqual(decode(v1)["flags"], 0x19)
        self.assertEqual(decode(bytes.fromhex(VECTORS[62]))["ad_type"], 0xFF)


if __name__ == "__main__":
    unittest.main()
