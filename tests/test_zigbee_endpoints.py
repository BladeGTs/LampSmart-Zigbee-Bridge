"""Run the endpoint builder, real Zigbee callbacks and queues against a fake SDK."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class TestZigbeeEndpoints(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        path = Path(temp.name)
        for header in ("esp_err.h", "esp_log.h", "esp_zigbee_core.h", "esp_timer.h",
                       "aps/esp_zigbee_aps.h", "ha/esp_zigbee_ha_standard.h",
                       "freertos/FreeRTOS.h", "freertos/queue.h", "freertos/task.h"):
            (path / header).parent.mkdir(exist_ok=True)
            (path / header).touch()
        cls.exe = path / "zigbee-endpoints"
        subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", "-I", str(path), "-I", "main",
                        "tests/zigbee_endpoints_host.c", "main/bridge_filter.c",
                        "-o", str(cls.exe)], cwd=ROOT, check=True)

    def simulate(self, name):
        subprocess.run([self.exe, name], check=True, timeout=3)

    def test_only_chandelier_without_paired_bar(self):
        self.simulate("single")

    def test_independent_descriptors_queues_and_local_writes(self):
        self.simulate("queues")

    def test_bar_does_not_trigger_or_cancel_chandelier_shortcuts(self):
        self.simulate("shortcuts")

    def test_only_hub_bar_requests_count_as_contact(self):
        self.simulate("hub")

    def test_bar_power_preserves_level_and_explicit_level_wins(self):
        self.simulate("power")

    def test_limit_repeats_once_after_normal_move_despite_retransmission(self):
        self.simulate("limit")

    def test_only_explicit_same_level_limit_from_coordinator(self):
        self.simulate("scope")

    def test_pending_repeat_cancelled_by_power_new_level_or_local_update(self):
        self.simulate("cancel")


if __name__ == "__main__":
    unittest.main()
