"""Exercise the remote and Zigbee consoles against an in-memory serial port."""
import importlib.util
from pathlib import Path
import sys
import unittest
from unittest.mock import patch
from types import SimpleNamespace


MULTI_MODULE_FIRMWARE = (b"0.9.0-rc1", b"0.9.0-rc2", b"0.9.0-rc3", b"0.9.0-rc4", b"0.9.0")


class Port:
    def __init__(self, firmware, pairing=b"disabled", state=b"joined"):
        self.firmware = firmware
        self.pairing = pairing
        self.state = state
        self.now = 0
        self.writes = []
        self.lines = []
        self.samples = []
        self.details = b""

    def open(self): pass
    def __enter__(self): return self
    def __exit__(self, *exc): pass
    def reset_input_buffer(self): pass
    def flush(self): pass

    def write(self, data):
        self.writes.append(data)
        if data == b"status\n":
            if self.samples:
                self.state, self.details = self.samples.pop(0)
            self.lines.append(b"READY lamp_c6 v1a group=00123456 swap=1 fw=" + self.firmware +
                              b" pairing=" + self.pairing + b" zb=" + self.state +
                              b" on=1 level=102 mireds=312 uptime=" + str(int(self.now)).encode() +
                              b" " + self.details)
        elif data == b"remote-listen\n":
            self.lines.extend([b"RX listening passive 75s", b"RX done total=4 matched=0",
                               b"I (2990) LAMP_ZB: ZB joined channel=25 endpoint=1"])
        elif data == b"remote-mode\n":
            self.lines.extend([b"REMOTE standby 90s", b"REMOTE cancelled",
                               b"REMOTE restarting bridge", b"I (2990) LAMP_ZB: ZB joined"])
        elif data == b"join\n":
            self.samples = [(b"searching", b""), (b"checking", b""), (b"joined", b"")]
        else:
            raise AssertionError(data)

    def readline(self):
        self.now += .2
        return self.lines.pop(0) if self.lines else b""


def console(script, fake):
    spec = importlib.util.spec_from_file_location(
        script, Path(__file__).resolve().parents[1] / "scripts" / (script + ".py"))
    mod = importlib.util.module_from_spec(spec)
    with patch.dict(sys.modules, {"serial": SimpleNamespace(Serial=lambda **kwargs: fake)}):
        spec.loader.exec_module(mod)
    mod.time = SimpleNamespace(monotonic=lambda: fake.now, sleep=lambda seconds: None)
    return mod


class TestRemoteConsole(unittest.TestCase):
    def run_session(self, action, firmware, accepted, pairing=b"disabled"):
        fake = Port(firmware, pairing)
        mod = console("remote", fake)
        with patch("builtins.print"):
            if accepted:
                mod.run("mock", action)
            else:
                with self.assertRaises(SystemExit):
                    mod.run("mock", action)
        return [s for s in fake.writes if s != b"status\n"]

    def test_receive_only(self):
        for fw in (b"0.5.0-rc2", b"0.5.0-rc3"):
            self.assertEqual(self.run_session("remote-listen", fw, True), [b"remote-listen\n"])
        for old in (b"0.4.0", b"0.5.0-rc1"):
            self.assertEqual(self.run_session("remote-listen", old, False), [])

    def test_standby_once(self):
        self.assertEqual(self.run_session("remote", b"0.4.0", False), [])
        for fw in (b"0.5.0-rc1", b"0.5.0-rc2", b"0.5.0-rc3"):
            self.assertEqual(self.run_session("remote", fw, True), [b"remote-mode\n"])

    def test_button_pairing(self):
        for action, command in (("remote", b"remote-mode\n"), ("remote-listen", b"remote-listen\n")):
            with self.subTest(action=action):
                for fw in (b"0.6.0", b"0.7.0", b"0.8.0", b"0.8.1", b"0.8.2", *MULTI_MODULE_FIRMWARE):
                    self.assertEqual(self.run_session(action, fw, True, b"button"), [command])
                    self.assertEqual(self.run_session(action, fw, False), [])
                for fw in (b"0.5.0-rc3", b"0.6.1", b"0.8.3"):
                    self.assertEqual(self.run_session(action, fw, False, b"button"), [])

    def test_wait_for_confirmed_link(self):
        for action in ("remote", "remote-listen"):
            for state in (b"checking", b"reconnecting"):
                with self.subTest(action=action, state=state):
                    fake = Port(b"0.8.0", b"button", state)
                    with self.assertRaisesRegex(SystemExit, "Timeout"):
                        console("remote", fake).run("mock", action)
                    self.assertEqual(set(fake.writes), {b"status\n"})


class TestZigbeeConsole(unittest.TestCase):
    def test_read_only(self):
        messages = [b"BOOT pressed", b"LAMP ready", b"REMOTE standby",
                    b"WARN BLE advertising power set failed: ESP_FAIL",
                    b"BAR SPI OK", b"ZB bar ep=2 level=254 complete tx=18"]
        for action in ("watch", "check"):
            for fw, pairing in ((b"0.5.0-rc3", b"disabled"), (b"0.6.0", b"button"),
                                (b"0.7.0", b"button"), (b"0.8.0", b"button"),
                                (b"0.8.1", b"button"), (b"0.8.2", b"button"),
                                *((version, b"button") for version in MULTI_MODULE_FIRMWARE)):
                for state in (b"idle", b"joined"):
                    with self.subTest(action=action, firmware=fw, state=state):
                        fake = Port(fw, pairing, state)
                        fake.lines.extend(messages)
                        with patch("builtins.print") as output:
                            console("zigbee", fake).run("mock", action)
                        self.assertEqual(set(fake.writes), {b"status\n"})
                        if action == "watch":
                            for message in messages:
                                output.assert_any_call(message.decode(), flush=True)

    def test_wait_and_report_unavailable(self):
        for state in (b"checking", b"reconnecting"):
            for action in ("check", "join"):
                with self.subTest(state=state, action=action):
                    fake = Port(b"0.8.0", b"button", state)
                    with patch("builtins.print"), self.assertRaisesRegex(
                            SystemExit, "unavailable.*zb=" + state.decode()):
                        console("zigbee", fake).run("mock", action)
                    self.assertEqual(set(fake.writes), {b"status\n"})
                    self.assertGreaterEqual(fake.now, 22)

    def test_join_does_not_replace_recovering_network(self):
        fake = Port(b"0.8.0", b"button")
        fake.samples = [(b"checking", b""), (b"reconnecting", b""), (b"idle", b"")]
        with patch("builtins.print"), self.assertRaisesRegex(SystemExit, "No new join"):
            console("zigbee", fake).run("mock", "join")
        self.assertEqual(set(fake.writes), {b"status\n"})

    def test_explicit_join_from_idle_once(self):
        for fw in (b"0.8.0", b"0.8.1", b"0.8.2", *MULTI_MODULE_FIRMWARE):
            with self.subTest(firmware=fw):
                fake = Port(fw, b"button", b"idle")
                with patch("builtins.print") as output:
                    console("zigbee", fake).run("mock", "join")
                self.assertEqual([x for x in fake.writes if x != b"status\n"], [b"join\n"])
                output.assert_any_call("Zigbee joined, monitoring commands", flush=True)

    def test_check_accepts_recovery_even_as_link_metrics_change(self):
        fake = Port(b"0.8.0", b"button")
        fake.samples = [(b"checking", b""), (b"reconnecting", b"")]
        fake.samples += [(b"joined", f"lqi={i}".encode()) for i in range(40)]
        with patch("builtins.print") as output:
            console("zigbee", fake).run("mock", "check")
        output.assert_any_call("Bridge ready", flush=True)
        self.assertEqual(set(fake.writes), {b"status\n"})
        self.assertTrue(5 <= fake.now < 10)

    def test_watch_tracks_link_metrics_but_not_uptime(self):
        fake = Port(b"0.9.0", b"button")
        fields = dict(probe=0, miss=0, retries=0, reset=1, lqi=100, ble_dbm=20, adv_ms=800)
        for name in (None, *fields):
            if name:
                fields[name] += 1
            details = " ".join(f"{k}={v}" for k, v in fields.items()).encode()
            fake.samples.append((b"joined", details))
        with patch("builtins.print") as output:
            console("zigbee", fake).run("mock", "watch")
        self.assertEqual(output.call_count, 1 + len(fields))
        self.assertGreater(len(fake.writes), output.call_count)
        self.assertEqual(set(fake.writes), {b"status\n"})

    def test_pairing_mismatch(self):
        for fw, pairing in ((b"0.6.0", b"disabled"), (b"0.5.0-rc3", b"button"),
                            (b"0.6.1", b"button"), (b"0.8.0", b"disabled"),
                            (b"0.8.1", b"disabled"), (b"0.8.2", b"disabled"),
                            *((version, b"disabled") for version in MULTI_MODULE_FIRMWARE),
                            (b"0.8.3", b"button")):
            with self.subTest(firmware=fw):
                fake = Port(fw, pairing)
                with self.assertRaisesRegex(SystemExit, "pairing="):
                    console("zigbee", fake).run("mock", "watch")
                self.assertEqual(fake.writes, [b"status\n"])
