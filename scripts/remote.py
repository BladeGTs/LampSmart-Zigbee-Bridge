"""One remote diagnostic session. Passive listening never enters sync standby."""
import sys
import time

import serial


BUTTON_FIRMWARE = ("0.6.0", "0.7.0", "0.8.0", "0.8.1", "0.8.2",
                   "0.9.0-rc1", "0.9.0-rc2", "0.9.0-rc3", "0.9.0-rc4", "0.9.0")
PASSIVE_FIRMWARE = ("0.5.0-rc2", "0.5.0-rc3", *BUTTON_FIRMWARE)


def run(name, action):
    if action not in ("remote", "remote-listen"):
        raise ValueError(action)
    passive = action == "remote-listen"
    port = serial.Serial(port=None, baudrate=115200, timeout=.2, write_timeout=1, exclusive=True)
    port.dtr = port.rts = False
    port.port = name
    port.open()
    with port:
        time.sleep(1.2)
        port.reset_input_buffer()
        deadline = time.monotonic() + 24
        poll = steady_since = 0
        entered = standby = False
        while time.monotonic() < deadline:
            now = time.monotonic()
            if now >= poll and not entered:
                port.write(b"status\n")
                port.flush()
                poll = now + 1
            text = port.readline().decode("utf-8", "replace").strip()
            if text.startswith(("ERR", "Guru Meditation", "abort()", "assert failed")):
                raise SystemExit(text)
            if text.startswith("RX ") and passive:
                print(text, flush=True)
                if text.startswith("RX listening passive"):
                    standby = True
                    deadline = now + 100
                if text.startswith("RX error"):
                    raise SystemExit("Passive scan failed")
            if text.startswith("REMOTE ") and not passive:
                print(text, flush=True)
                if text.startswith("REMOTE standby"):
                    standby = True
                    deadline = now + 120
                elif text == "REMOTE restarting bridge":
                    deadline = now + 25
            if text.startswith("ZB control") or "ESP-ROM:" in text:
                steady_since = 0
            if "LAMP_ZB: ZB joined" in text and entered and standby:
                print("Bridge rejoined Zigbee", flush=True)
                return
            if not text.startswith("READY lamp_c6 "):
                continue
            fields = dict(part.split("=", 1) for part in text.split() if "=" in part)
            firmware = fields.get("fw")
            pairing = "button" if firmware in BUTTON_FIRMWARE else "disabled"
            if passive and firmware not in PASSIVE_FIRMWARE:
                raise SystemExit("Passive remote diagnostics require " + ", ".join(PASSIVE_FIRMWARE))
            if (not text.startswith("READY lamp_c6 v1a ") or
                firmware not in ("0.5.0-rc1", *PASSIVE_FIRMWARE) or
                fields.get("swap") != "1" or fields.get("pairing") != pairing):
                raise SystemExit("Unexpected firmware or lamp profile")
            if entered:
                if not standby:
                    raise SystemExit("Bridge restarted without entering standby")
                continue
            if fields.get("zb") != "joined":
                steady_since = 0
                continue
            if not steady_since:
                steady_since = now
            elif now - steady_since >= 5:
                entered = True
                deadline = now + 15
                port.write(b"remote-listen\n" if passive else b"remote-mode\n")
                port.flush()
        raise SystemExit("Timeout. No automatic retry. Check the bridge with ./lamp check.")


if __name__ == "__main__":
    run(sys.argv[1], sys.argv[2])
