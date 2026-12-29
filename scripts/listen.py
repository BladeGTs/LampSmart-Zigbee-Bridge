"""Run one receive-only test, showing lighting commands without BLE addresses."""
import re
import sys
import time
import serial
from decode_lamp import decode

def request(port, command):
    if command not in ("listen", "status", "stop", "help"):
        raise ValueError("Unsupported diagnostic command")
    port.write((command+"\n").encode("ascii"))
    port.flush()

def listen(name, check=False):
    port = serial.Serial(port=None, baudrate=115200, timeout=.35, write_timeout=1, exclusive=True)
    port.dtr = port.rts = False
    port.port = name
    port.open()
    with port:
        request(port, "status")
        start = time.monotonic()
        deadline = start + 7
        retry = start + 1
        listening = False
        stopped = False
        help_ok = False
        rx_ok = False
        while time.monotonic() < deadline:
            text = port.readline().decode("utf-8","replace").strip()
            now = time.monotonic()
            if not listening and now > retry:
                request(port, "status")
                retry = now+1
            if text.startswith("READY lamp_c6 ") and not listening:
                print(text, flush=True)
                if check:
                    if "pairing=disabled" not in text.split():
                        raise SystemExit("Firmware does not report disabled pairing")
                    request(port, "help")
                request(port, "listen")
                listening = True
                start = now
                deadline = start + (15 if check else 96)
            elif check and text.startswith("status |"):
                print(text, flush=True)
                help_ok = "pair" not in text.lower() and "listen" in text
            elif check and text.startswith("RX lamp "):
                continue
            elif text.startswith("RX lamp "):
                match = re.fullmatch(r'RX lamp rssi=(-?\d+) ad=([0-9a-f]{40,62})',text)
                if match:
                    packet = decode(bytes.fromhex(match[2]))
                    if packet:
                        print(f"{now-start:.2f}s {match[1]} dBm",packet,flush=True)
                    else:
                        print(f"{now-start:.2f}s {match[1]} dBm unrecognized lighting format",flush=True)
            elif text.startswith("RX "):
                print(text,flush=True)
                if check and text.startswith("RX listening passive"):
                    rx_ok = True
                if check and text.startswith("RX stats ") and not stopped:
                    request(port, "stop")
                    stopped = True
                if text.startswith("RX done"):
                    if check and not (help_ok and rx_ok and stopped):
                        raise SystemExit("Incomplete diagnostic response")
                    return
                if text.startswith("RX error"): raise SystemExit(2)
            elif text.startswith(("ERR", "E (", "Guru Meditation")):
                print(text,flush=True)
                raise SystemExit(2)
            elif "App version:" in text:
                print(text,flush=True)
        if listening:
            request(port, "stop")
        raise SystemExit("Receiver timeout")

if __name__ == "__main__":
    listen(sys.argv[1], sys.argv[2:] == ["check"])
