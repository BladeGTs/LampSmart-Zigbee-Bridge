"""Host-only checks of the V1A lamp pairing frame, without a radio or SDK."""
import ctypes
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
BYTE = ctypes.c_uint8

# Captured from the original 0.3.0-v1a C encoder on a host with esp_random()
# fixed to the indicated seed, synthetic group IDs and the first TX counter.
VECTORS = (
    (0xA1B2C3D4, 0xC340, "0201191b0377f8b65f2b5e00fc3151cc919b23274abbfc3ea13757195b8b1e"),
    (0x6E037F00, 0x0000, "0201191b0377f8b65f2b5e00fc3151ccba96082a4abbfcb1a3f455a2d65e53"),
    (0x00123456, 0xFFF4, "0201191b0377f8b65f2b5e00fc3151ccd09462284abbfc168c0b7a4163e8fa"),
    (0xFEDCB987, 0xFFFF, "0201191b0377f8b65f2b5e00fc3151cc5b95e9294abbfc1af3f4056057df6a"),
)


class TestLampPairFrame(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        lib = Path(temp.name) / "pair.so"
        subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror", "-fPIC",
                        "-shared", str(ROOT / "main/remote_packet.c"), "-o", str(lib)],
                       check=True)
        cls.pair = ctypes.CDLL(str(lib)).lamp_pair_frame
        cls.pair.argtypes = [ctypes.c_uint32, ctypes.c_uint16, ctypes.POINTER(BYTE)]
        cls.pair.restype = None

    def test_original_pairing_image(self):
        for group, seed, expected in VECTORS:
            with self.subTest(group=hex(group), seed=hex(seed)):
                buffer = bytearray([0xCC] * 33)
                self.pair(group, seed, (BYTE * 31).from_buffer(buffer, 1))
                self.assertEqual(buffer, b"\xcc" + bytes.fromhex(expected) + b"\xcc")


if __name__ == "__main__":
    unittest.main()
