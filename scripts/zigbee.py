"""Read bridge diagnostics. Only the explicit join action starts Zigbee steering."""
import sys
import time

import serial


STATUS_KEYS = ("zb", "rx", "tx", "on", "level", "mireds",
               "probe", "miss", "retries", "reset", "lqi", "ble_dbm", "adv_ms")
RECOVERING = ("checking", "reconnecting")
BUTTON_FIRMWARE = ("0.6.0", "0.7.0", "0.8.0", "0.8.1", "0.8.2",
                   "0.9.0-rc1", "0.9.0-rc2", "0.9.0-rc3", "0.9.0-rc4", "0.9.0")


def run(name, action):
    if action not in ("check", "join", "watch"):
        raise ValueError(action)
    port = serial.Serial(port=None, baudrate=115200, timeout=.25, write_timeout=1, exclusive=True)
    port.dtr = port.rts = False
    port.port = name
    port.open()
    with port:
        start = time.monotonic()
        deadline = start + (165 if action == "watch" else 22)
        poll = start + 1
        requested = False
        saved_network = False
        last = state = None
        steady = 0
        while time.monotonic() < deadline:
            text = port.readline().decode("utf-8", "replace").strip()
            now = time.monotonic()
            if now >= poll:
                port.write(b"status\n")
                port.flush()
                poll = now + (3 if requested or action == "watch" else 1)
            if text.startswith("READY lamp_c6 "):
                info = dict(part.split("=", 1) for part in text.split() if "=" in part)
                pairing = "button" if info.get("fw") in BUTTON_FIRMWARE else "disabled"
                if info.get("pairing") != pairing or "zb" not in info:
                    raise SystemExit(f"Expected Zigbee bridge with pairing={pairing}")
                if state != info["zb"]:
                    state = info["zb"]
                    steady = now
                key = tuple(info.get(field) for field in STATUS_KEYS)
                if key != last:
                    print(text, flush=True)
                    last = key
                if state == "error":
                    raise SystemExit("Bridge initialization failed")
                if action == "check" and state in ("idle", "joined", "searching") and now - steady > 1.7:
                    print("Bridge ready", flush=True)
                    return
                if action == "join":
                    if state == "joined":
                        print("Zigbee joined, monitoring commands", flush=True)
                        action = "watch"
                        deadline = now + 150
                    elif state in RECOVERING:
                        saved_network = True
                    elif not requested and state == "idle":
                        if saved_network:
                            raise SystemExit("Zigbee recovery stopped. No new join started.")
                        port.write(b"join\n")
                        port.flush()
                        requested = True
                        deadline = now + 68
                    elif requested and state == "idle":
                        raise SystemExit("Join window ended")
            elif text.startswith(("BOOT ", "BAR ", "LAMP ", "REMOTE ", "WARN BLE ", "ERR", "E (", "W (")) or any(
                x in text for x in ("App version:", "LAMP_ZB:", "LAMPSMART_BLE:", "ZB control", "ZB bar", "ZB searching",
                                    "Guru Meditation", "abort()", "assert failed", "Backtrace:",
                                    "ESP_ERROR_CHECK failed", "ESP-ROM:", "Zigbee assertion")
            ):
                print(text, flush=True)
                if text.startswith("ERR") or "Guru Meditation" in text or "abort()" in text:
                    raise SystemExit("Bridge error")
        if action != "watch" and state in RECOVERING:
            raise SystemExit(f"Zigbee link unavailable or unconfirmed (zb={state}).")
        if action != "watch" or not last:
            raise SystemExit("Bridge timeout")


if __name__ == "__main__":
    run(sys.argv[1], sys.argv[2])
