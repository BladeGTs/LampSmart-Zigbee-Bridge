"""Host-only checks for two LampSmart 2.11 remote configuration frames and replies."""
from binascii import crc_hqx
import ctypes
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
BYTE = ctypes.c_uint8
PTR = ctypes.POINTER(BYTE)
GROUP = 0xA1B2C3D4  # Synthetic address, wire ID D4 C0, source B2.
FLAGS = bytes.fromhex("02 01 06")
FIXED = bytes.fromhex("0201061bff77f8b65f2b5e00fc31513a45e788a48b1df471a3f45568cfe6a5")
# Independent vectors for the signed byte shift in MessageUtils.c(), seed 0x5A.
ADDRESSED = {
    0x7F: bytes.fromhex("0201061afff9084913f069254e3151ba58b30b6ce77b0271b4ae55328d2a"),
    0x80: bytes.fromhex("0201061afff9084913f069254e3151ba58b30b6ce77bfd71b45155325411"),
}
# Whitening stream for channel 37 after skipping 13 bytes, including company ID.
MASK = bytes.fromhex("77f8e346e9abd09e5333d8ba980824cb3bfc71a3f45568cfa919")


def decode_payload(frame):
    return bytes(int(f"{byte ^ mask:08b}"[::-1], 2)
                 for byte, mask in zip(frame[5:], MASK))


def manufacturer(payload):
    return bytes([len(payload) + 1, 0xFF]) + payload


class TestRemotePackets(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        lib = Path(temp.name) / "remote.so"
        subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror", "-fPIC",
                        "-shared", str(ROOT / "main/remote_packet.c"), "-o", str(lib)],
                       check=True)
        cls.codec = ctypes.CDLL(str(lib))
        cls.codec.remote_frames.argtypes = [ctypes.c_uint32, BYTE, BYTE, PTR, PTR]
        cls.codec.remote_frames.restype = None
        cls.codec.remote_ack.argtypes = [PTR, ctypes.c_size_t, ctypes.c_uint32]
        cls.codec.remote_ack.restype = ctypes.c_int

    def frames(self, group, counter, seed):
        # Guard both ends, especially the addressed frame (no trailing 0xAA).
        a = bytearray([0xCC] * 33)
        b = bytearray([0xCC] * 32)
        self.codec.remote_frames(group, counter, seed,
                                 (BYTE * 31).from_buffer(a, 1), (BYTE * 30).from_buffer(b, 1))
        self.assertEqual((a[0], a[-1], b[0], b[-1]), (0xCC,) * 4)
        self.assertEqual(a[1:-1], FIXED)
        return bytes(b[1:-1])

    def ack(self, ad, group=GROUP):
        return self.codec.remote_ack((BYTE * len(ad)).from_buffer_copy(ad), len(ad), group)

    def test_reference_frames(self):
        for counter, expected in ADDRESSED.items():
            self.assertEqual(self.frames(GROUP, counter, 0x5A), expected)
        fixed = decode_payload(FIXED)
        self.assertEqual(fixed, bytes.fromhex("0000aa9843af0b46464647fffe0101026410000000000000f23d"))
        self.assertEqual(crc_hqx(fixed[3:8] + fixed[10:-2], 0xFFFF), int.from_bytes(fixed[-2:], "big"))

    def test_address_mask_signed_counter_and_crc(self):
        for group in (0, 0xFFFFFFFF, GROUP, 0x00B2C0D4, 0x6E037F00):
            for counter in (0, 1, 0x7F, 0x80, 0x81, 0xFF):
                for seed in (0, 0x5A, 0xFF):
                    with self.subTest(group=hex(group), counter=counter, seed=seed):
                        frame = self.frames(group, counter, seed)
                        self.assertEqual(frame[:5], FLAGS + b"\x1a\xff")
                        raw = decode_payload(frame)
                        self.assertEqual(raw[:12], bytes.fromhex("710f55aa9843af0b46464647"))
                        self.assertEqual(raw[12:14], (group & 0xF0FF).to_bytes(2, "little"))
                        signed = ctypes.c_int8(counter).value
                        self.assertEqual(raw[14:23], bytes([
                            0x12, 0x34, 2, counter, 0, ((group >> 16) & 255) ^ seed,
                            ((signed >> 8) & 255) ^ seed, 0, seed,
                        ]))
                        crc = crc_hqx(raw[11:23], 0xFFFF ^ seed)
                        self.assertEqual(raw[23:], crc.to_bytes(2, "big"))

    def test_generic_and_addressed_replies(self):
        for flags in (b"", FLAGS, bytes.fromhex("02 01 1a")):
            for payload, expected in ((bytes.fromhex("f1 ff 47 ff fe 02"), 1),
                                      (bytes.fromhex("f0 ff d4 c0 02"), 2)):
                # The second manufacturer ID byte is ignored by the scan callback.
                self.assertEqual(self.ack(flags + manufacturer(payload[:1] + b"\0" + payload[2:])),
                                 expected)
                for extra in (b"", b"\x00\xaa", bytes(31 - len(flags) - 2 - len(payload))):
                    ad = flags + manufacturer(payload + extra)
                    self.assertEqual(self.ack(ad), expected)
                    self.assertEqual(self.ack(ad, 0x00B2C0D4), expected)
                    self.assertEqual(self.ack(ad, GROUP ^ 1), 1 if expected == 1 else 0)
                    self.assertEqual(self.ack(ad, GROUP ^ 0x1000), 1 if expected == 1 else 0)

    def test_reject_invalid_or_truncated_replies(self):
        self.assertEqual(self.codec.remote_ack(None, 0, GROUP), 0)
        self.assertEqual(self.codec.remote_ack(None, 8, GROUP), 0)
        for payload in (bytes.fromhex("f1 ff 47 ff fe 02"), bytes.fromhex("f0 ff d4 c0 02")):
            field = manufacturer(payload)
            for flags in (b"", FLAGS):
                ad = flags + field
                for n in range(len(ad)):
                    self.assertEqual(self.ack(ad[:n]), 0)
                for n in range(len(payload)):
                    self.assertEqual(self.ack(flags + manufacturer(payload[:n])), 0)
                for i in (0, 1, 2, *range(4, len(field))):
                    bad = bytearray(field)
                    bad[i] ^= 0x10
                    self.assertEqual(self.ack(flags + bad), 0)
                oversized = flags + manufacturer(payload + bytes(32 - len(ad)))
                self.assertEqual(len(oversized), 32)
                self.assertEqual(self.ack(oversized), 0)
                for bad in (ad + b"\0", ad + field, FLAGS + FLAGS + field,
                            b"\x02\x09\x06" + field, b"\x01\x01\x06" + field):
                    self.assertEqual(self.ack(bad), 0)
        for request in (FIXED, *ADDRESSED.values()):
            self.assertEqual(self.ack(request), 0)


if __name__ == "__main__":
    unittest.main()
