"""Exercise the Xiaomi session with simulated SPI, storage and clock."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class TestXiaomiSession(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        path = Path(temp.name)
        for header in ("esp_err.h", "esp_timer.h", "esp_random.h", "esp_system.h", "nvs.h"):
            (path / header).touch()
        cls.exe = path / "xiaomi-session"
        subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror",
                        "-I", str(path), "-I", "main", "tests/xiaomi_session_host.c",
                        "main/xiaomi_packet.c", "-o", str(cls.exe)], cwd=ROOT, check=True)

    def simulate(self, scenario):
        subprocess.run([self.exe, scenario], stdout=subprocess.PIPE, timeout=3, check=True)

    def test_idle_check_and_unconfigured_commands_are_passive(self):
        self.simulate("passive")

    def test_three_distinct_counters_and_explicit_save(self):
        self.simulate("learn")

    def test_repeated_counters_and_bad_crc_do_not_count(self):
        self.simulate("duplicates")

    def test_two_valid_remotes_block_save_even_after_learning(self):
        self.simulate("conflict")

    def test_save_checks_for_conflict_still_in_rx_fifo(self):
        self.simulate("queued-conflict")

    def test_stop_and_timeout_discard_candidate(self):
        for case in ("stop", "timeout", "expired-save"):
            with self.subTest(case=case):
                self.simulate(case)

    def test_saved_remote_and_manual_commands_outside_listening(self):
        self.simulate("manual")

    def test_radio_and_storage_failures_do_not_enable_transmission(self):
        for case in ("listen-error", "read-error", "storage-error"):
            with self.subTest(case=case):
                self.simulate(case)


if __name__ == "__main__":
    unittest.main()
