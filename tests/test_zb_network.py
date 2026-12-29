"""Exercise the actual Zigbee recovery code with a fake clock and no radio."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class TestZigbeeNetwork(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        path = Path(temp.name)
        for header in ("esp_err.h", "esp_attr.h", "esp_log.h", "esp_system.h",
                       "esp_timer.h", "esp_zigbee_core.h", "freertos/FreeRTOS.h"):
            (path / header).parent.mkdir(exist_ok=True)
            (path / header).touch()
        cls.exe = path / "network"
        subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", "-I", str(path), "-I", "main",
                        "tests/zb_network_host.c", "-o", str(cls.exe)], cwd=ROOT, check=True)

    def simulate(self, scenario, *args):
        return subprocess.check_output([str(self.exe), scenario, *args],
                                       text=True, timeout=3).strip()

    def test_explicit_steering_only_on_new_device(self):
        self.simulate("steer")

    def test_passive_coordinator_never_causes_restart(self):
        self.simulate("passive")

    def test_probe_timeout_stale_callbacks_and_contact(self):
        self.simulate("probes")

    def test_unavailable_and_parent_loss_only_expedite_probe(self):
        self.simulate("warnings")

    def test_one_success_never_arms_restart(self):
        self.simulate("unarmed")

    def test_recovery_restart_preserves_only_the_boot_cookie(self):
        # A fresh process drops all normal RAM, exactly as on a software reboot.
        cookie = self.simulate("restart")
        self.assertNotEqual(int(cookie), 0)
        self.simulate("auto", cookie)
        self.simulate("cold", cookie)

    def test_real_command_cancels_restart_while_silent(self):
        self.simulate("cancel")

    def test_offline_initialization_backoff_and_recovery(self):
        self.simulate("backoff")

    def test_lost_callback_and_commissioning_in_progress(self):
        self.simulate("busy")

    def test_leave_with_and_without_rejoin(self):
        self.simulate("leave")

    def test_recovery_without_reboot_signal(self):
        self.simulate("local")

    def test_fatal_error_stops_monitor(self):
        self.simulate("failure")


if __name__ == "__main__":
    unittest.main()
