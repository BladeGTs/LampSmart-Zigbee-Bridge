"""Exercise power and the 30% shortcut using a simulated ZCL store."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class TestPresetBridge(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        source = (ROOT / "main/zigbee.c").read_text()
        # Leave network commissioning and ESP tasks out of the host build.
        callbacks = source[source.index("#define ONOFF "):source.index("static void stack_task(")]
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        path = Path(temp.name)
        (path / "bridge_under_test.inc").write_text(callbacks)
        (path / "esp_err.h").write_text("typedef int esp_err_t;\n")
        (path / "esp_zigbee_core.h").write_text("typedef struct endpoint_list esp_zb_ep_list_t;\n")
        cls.exe = path / "preset-bridge"
        subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", "-I", str(path), "-I", "main",
                        "tests/preset_bridge_host.c", "main/light_state.c", "main/bridge_filter.c",
                        "-o", str(cls.exe)],
                       cwd=ROOT, check=True)

    def test_local_and_unsolicited_changes(self):
        subprocess.run([self.exe, "local"], check=True)

    def test_invalid_callbacks_do_not_change_target(self):
        subprocess.run([self.exe, "invalid"], check=True)

    def test_explicit_and_repeated_evening(self):
        subprocess.run([self.exe, "evening"], check=True)

    def test_temperature_and_new_level_override_evening(self):
        subprocess.run([self.exe, "override"], check=True)

    def test_evening_requires_final_level_and_unexpired_request(self):
        subprocess.run([self.exe, "fade"], check=True)

    def test_power_and_evening_command_order(self):
        subprocess.run([self.exe, "power"], check=True)

    def test_remote_then_repeat_off_or_on_with_and_without_callback(self):
        subprocess.run([self.exe, "repeat"], check=True)

    def test_repeat_cancelled_by_new_request_local_write_or_network_loss(self):
        subprocess.run([self.exe, "cancel"], check=True)

    def test_repeat_does_not_override_night_mode_or_newer_off(self):
        subprocess.run([self.exe, "priority"], check=True)

    def test_only_valid_explicit_same_state_power_from_hub_can_repeat(self):
        subprocess.run([self.exe, "frames"], check=True)

    def test_evening_supersedes_queued_power_on(self):
        subprocess.run([self.exe, "filter"], check=True)


if __name__ == "__main__":
    unittest.main()
