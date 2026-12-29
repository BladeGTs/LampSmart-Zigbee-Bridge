"""Drive the real button, controls and session code with a simulated clock."""
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest


ROOT = Path(__file__).resolve().parents[1]


class TestControls(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        path = Path(temp.name)
        # controls_host.c provides the hardware API in place of these SDK headers.
        for header in ("driver/gpio.h", "esp_err.h", "esp_timer.h", "esp_attr.h",
                       "esp_gap_ble_api.h", "esp_random.h", "esp_system.h",
                       "freertos/FreeRTOS.h", "freertos/event_groups.h", "freertos/task.h"):
            (path / header).parent.mkdir(exist_ok=True)
            (path / header).touch()
        cls.exe = path / "controls"
        subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror",
                        "-I", str(path), "-I", "main", "tests/controls_host.c",
                        "main/button.c", "main/remote_packet.c", "-o", str(cls.exe)],
                       cwd=ROOT, check=True)

    def simulate(self, hold=6000, network="joined", press=500, duration=200,
                 stop=-1, fault="none"):
        args = map(str, (hold, network, press, duration, stop, fault))
        out = subprocess.check_output([str(self.exe), *args], text=True, timeout=3)
        keys = "resets joins scans frames starts stops first last now led".split()
        return SimpleNamespace(**dict(zip(keys, map(int, out.splitlines()[-1].split()))))

    def assert_leds(self, timeline, commands=()):
        args = [str(x) for ms, state, down, _ in timeline
                for x in (ms, state, down, int(ms in commands))]
        out = subprocess.check_output([str(self.exe), "--timeline", *args], text=True, timeout=3)
        actual = [int(line[4:], 16) for line in out.splitlines() if line.startswith("LED ")]
        self.assertEqual(actual, [color for _, _, _, color in timeline])

    def test_command_pulse_is_rate_limited_and_restores_led(self):
        cyan, green = 0x00ffff, 0x00ff00
        # Send dimmer changes every 20 ms, even while the initial green is on.
        commands = range(200, 3200, 20)
        timeline = []
        for ms in range(0, 3300, 20):
            pulse = any(start <= ms < start + 160 for start in (200, 1200, 2200))
            timeline.append((ms, "joined", 0, cyan if pulse else green if ms < 1800 else 0))
        self.assert_leds(timeline, commands)

    def test_command_pulse_does_not_hide_error_or_button(self):
        self.assert_leds([
            (0, "joined", 0, 0x00ffff), (60, "error", 0, 0xff0000),
            (1200, "error", 0, 0xff0000), (1220, "joined", 0, 0x00ff00),
            (2400, "joined", 1, 0), (2460, "joined", 1, 0),
            (7400, "joined", 1, 0xffa000), (12400, "joined", 1, 0xc300ff),
            (17400, "joined", 1, 0x0000ff), (17800, "joined", 0, 0x0000ff),
            (17860, "checking", 0, 0x0000ff), (18000, "joined", 0, 0x00ff00),
            (19780, "joined", 0, 0x00ff00), (19800, "joined", 0, 0),
            (19820, "joined", 0, 0x00ffff), (19980, "joined", 0, 0),
        ], commands=(0, 1200, 2400, 7400, 12400, 17400, 17860, 18000, 19780, 19820))

    def test_link_pulses_and_single_recovery(self):
        blue, red, green = 0x0000ff, 0xff0000, 0x00ff00
        self.assert_leds([
            (0, "starting", 0, 0), (360, "checking", 0, blue),
            (500, "checking", 0, blue), (520, "checking", 0, 0),
            (2340, "checking", 0, 0), (2360, "checking", 0, blue),
            (2600, "joined", 0, green), (4380, "joined", 0, green),
            (4400, "joined", 0, 0), (7000, "joined", 0, 0),
            (7800, "checking", 0, blue), (8100, "joined", 0, 0),
            (8540, "reconnecting", 0, red), (8700, "reconnecting", 0, 0),
            (10540, "reconnecting", 0, red), (10700, "reconnecting", 0, 0),
            (12300, "checking", 0, blue), (12340, "joined", 0, green),
            (14140, "joined", 0, 0), (80000, "joined", 0, 0),
            (80100, "error", 0, red), (85000, "error", 0, red),
            (86000, "joined", 0, green), (88000, "joined", 0, 0),
        ])

    def test_manual_colors_and_watch_take_priority(self):
        self.assert_leds([
            (0, "checking", 0, 0x0000ff), (320, "checking", 0, 0),
            (500, "checking", 1, 0), (560, "checking", 1, 0),
            (2000, "checking", 1, 0), (5500, "checking", 1, 0xffa000),
            (6000, "reconnecting", 1, 0xffa000), (10500, "error", 1, 0xc300ff),
            (15500, "error", 1, 0x0000ff), (16500, "checking", 0, 0x0000ff),
            (16560, "checking", 0, 0), (16800, "checking", 0, 0x0000ff),
            (17600, "reconnecting", 0, 0x0000ff), (18000, "joined", 0, 0x00ff00),
            (19780, "joined", 0, 0x00ff00), (19800, "joined", 0, 0),
        ])

    def test_manual_check_timeout_and_result(self):
        self.assert_leds([
            (0, "checking", 0, 0x0000ff), (320, "checking", 0, 0),
            (500, "checking", 1, 0), (560, "checking", 1, 0),
            (15500, "checking", 1, 0x0000ff), (16500, "checking", 0, 0x0000ff),
            (16560, "checking", 0, 0), (76900, "checking", 0, 0x0000ff),
            (77060, "checking", 0, 0xff0000), (78000, "checking", 0, 0xff0000),
            (78860, "checking", 0, 0), (80000, "checking", 0, 0x0000ff),
        ])

    def test_inactive_or_cancelled(self):
        for kwargs in (dict(hold=200), dict(hold=4980), dict(hold=21000),
                       dict(hold=10000), dict(hold=15000),  # no preview of next mode
                       dict(network="searching"), dict(fault="held"),
                       dict(fault="busy"), dict(fault="led")):
            with self.subTest(**kwargs):
                r = self.simulate(**kwargs)
                self.assertEqual((r.resets, r.joins, r.frames, r.starts), (0, 0, 0, 0))

    def test_no_fresh_confirmation(self):
        for hold in (6000, 11000):
            for kwargs in (dict(duration=0), dict(press=0, duration=900),
                           dict(duration=80), dict(duration=2000), dict(press=89900),
                           dict(fault="power"), dict(fault="profile"),
                           dict(fault="unready"), dict(fault="setup")):
                with self.subTest(hold=hold, **kwargs):
                    r = self.simulate(hold, **kwargs)
                    self.assertEqual((r.scans, r.frames, r.starts, r.stops), (0, 0, 0, 0))
                    if kwargs.get("duration") == 0:
                        self.assertEqual(r.resets, 2)
                        self.assertTrue(90000 <= r.now < 91000)

    def test_lamp_deadline_and_stop(self):
        for stop in (-1, 2000):
            r = self.simulate(stop=stop)
            self.assertEqual((r.resets, r.scans, r.frames, r.starts, r.stops), (2, 0, 1, 1, 1))
            self.assertGreaterEqual(r.first, 750)  # 500 ms, 200 ms tap, then debounce
            if stop < 0:
                self.assertEqual(r.last - r.first, 25000)
            else:
                self.assertTrue(2250 <= r.last < 2300)

    def test_missing_ble_completion_restarts(self):
        for fault in ("lost-start", "lost-stop"):
            r = self.simulate(fault=fault)
            self.assertEqual((r.resets, r.frames, r.starts), (2, 1, 1))
            self.assertGreaterEqual(r.stops, 1)
            self.assertLess(r.now - r.first, 26000)

    def test_remote_limited_to_ten_pairs(self):
        r = self.simulate(11000)
        self.assertEqual((r.resets, r.scans, r.frames, r.starts, r.stops), (2, 1, 20, 20, 20))
        self.assertEqual(r.last - r.first, 4000)

    def test_remote_ack_stops_transmission(self):
        r = self.simulate(11000, fault="generic-ack")
        self.assertEqual((r.resets, r.scans, r.frames, r.starts, r.stops), (2, 1, 2, 2, 2))
        self.assertEqual(r.last - r.first, 200)

    def test_zigbee_keeps_saved_network(self):
        for network in ("joined", "checking", "reconnecting", "searching", "idle"):
            with self.subTest(network=network):
                r = self.simulate(16000, network)
                self.assertEqual((r.resets, r.scans, r.starts), (0, 0, 0))
                self.assertEqual(r.joins, int(network == "idle"))
                if network == "joined":
                    self.assertEqual(r.led, 0x00ff00)


if __name__ == "__main__":
    unittest.main()
