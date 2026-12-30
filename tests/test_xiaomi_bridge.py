"""Verify endpoint 2 using a fake radio, Zigbee queue and persistent storage."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class TestXiaomiBridge(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        path = Path(temp.name)
        for header in ("esp_err.h", "esp_timer.h", "esp_random.h", "esp_system.h", "nvs.h"):
            (path / header).touch()
        cls.exe = path / "xiaomi-bridge"
        subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror",
                        "-I", str(path), "-I", "main", "tests/xiaomi_bridge_host.c",
                        "main/xiaomi_packet.c", "-o", str(cls.exe)], cwd=ROOT, check=True)

    def simulate(self, *args):
        result = subprocess.run([self.exe, *args], stdout=subprocess.PIPE,
                                text=True, timeout=3, check=True)
        return result.stdout

    def test_no_endpoint_without_a_valid_remote(self):
        for scenario in ("missing", "invalid"):
            with self.subTest(scenario=scenario):
                self.simulate(scenario)

    def test_power_changes_only_on_edges(self):
        self.simulate("power")

    def test_slider_reaches_max_from_every_level_even_with_two_missing_commands(self):
        self.simulate("slider")

    def test_only_explicit_same_limit_requests_can_restart_a_completed_sweep(self):
        for scenario in ("repeat-max", "repeat-min"):
            with self.subTest(scenario=scenario):
                self.simulate(scenario)

    def test_level_sweep_stops_immediately_on_off_remote_or_tx_error(self):
        for scenario in ("interrupt-off", "repeat-off", "interrupt-puck", "interrupt-error"):
            with self.subTest(scenario=scenario):
                self.simulate(scenario)

    def test_one_percent_supersedes_a_running_maximum_request(self):
        self.simulate("change-target")

    def test_temperature_and_brightness_are_independent(self):
        self.simulate("temperature")

    def test_thirty_percent_is_a_regular_level_and_next_move_is_relative(self):
        self.simulate("relative")

    def test_training_suppresses_transmission(self):
        self.simulate("training")
        self.simulate("training-mid-sweep")

    def test_failed_radio_transmission_is_not_retried(self):
        self.simulate("failure")

    def test_remote_filters_copies_corruption_and_other_ids_without_echo(self):
        self.simulate("remote")

    def test_puck_wheel_steps_report_level_and_temperature_without_tx(self):
        self.simulate("wheel")

    def test_console_command_is_published_without_second_transmission(self):
        self.simulate("console")

    def test_sync_changes_only_the_assumed_state(self):
        self.simulate("sync")

    def test_restore_committed_state_in_a_fresh_process_without_tx(self):
        # Carry over only the committed NVS value, never process globals.
        snapshot = self.simulate("store").splitlines()[-1]
        self.assertRegex(snapshot, r"^NVS=[0-9a-f]{16}$")
        self.simulate("restore", snapshot[4:])
        self.simulate("different-id", snapshot[4:])

    def test_offline_settings_survive_reboot_and_apply_only_when_switched_on(self):
        snapshot = self.simulate("defer").splitlines()[-1]
        self.assertRegex(snapshot, r"^NVS=[0-9a-f]{16}$")
        self.simulate("resume", snapshot[4:])


if __name__ == "__main__":
    unittest.main()
