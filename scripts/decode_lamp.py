"""Decode a saved LampSmart/FanLamp BLE AD byte string. No radio or port access.

Protocol reference: NicoIIT/ha-ble-adv, custom_components/ble_adv/codecs/fanlamp.py
V2 whitening table: QB4-dev/esp-lampsmart-ble 1.0.3, src/lampsmart_ble.c.
CRC confirms packet integrity, not the identity or ownership of the sender.
"""
import argparse
from binascii import crc_hqx
import json

_XOR = bytes.fromhex(
    "b7fd9326363ff7cc34a5e5f171d83115"
    "04c723c31896059a071280e2eb27b275"
    "d0efaafb434d338545f9027f503c9fa8"
    "51a3408f929d38f5bcb6da2110fff3d2"
    "e0323a0a4906245cc2d3ac629195e479"
    "e7c8376d8dd54ea96c56f4ea657aae08"
    "e1f8981169d98e949b1e87e9ce5528df"
    "8ca1890dbfe6426841992d0fb054bb16"
)
_V1_HEADERS = {
    bytes.fromhex("77f8b65f2b5e00fc3151"): "v1a",
    bytes.fromhex("f9084913f069254e3151ba"): "v1b",
    bytes.fromhex("6255188752b65f2b5e00fc3151"): "lamp_remote",
    bytes.fromhex("5655188752b65f2b5e00fc3151"): "fan_remote",
    bytes.fromhex("5555188752b65f2b5e00fc3151"): "fan_remote3",
    bytes.fromhex("f0ffb65f2b5e00fc3151"): "fan_short",
}
_NAMES = {
    0x04: "brighter", 0x05: "dimmer", 0x06: "warmer", 0x07: "cooler",
    0x09: "toggle", 0x10: "on", 0x11: "off", 0x12: "secondary_on",
    0x13: "secondary_off", 0x21: "light", 0x22: "rgb", 0x23: "night",
    0x28: "pair", 0x45: "unpair", 0x6F: "all_off",
}
_STEPS = {0x14: "brighter", 0x28: "dimmer", 0x18: "cooler", 0x24: "warmer"}
_REV = bytes(int(f"{n:08b}"[::-1], 2) for n in range(256))


def _v1_payload(data, state):
    result = bytearray()
    for b in data:
        for i in range(8):
            state <<= 1
            if state & 128:
                state ^= 0x11
                b ^= 1 << i
            state &= 127
        result.append(_REV[b])
    return bytes(result)


def _v1(kind, data):
    for header, form in _V1_HEADERS.items():
        if data.startswith(header):
            break
    else:
        return None
    if (kind == 0xFF) != (form not in ("v1a", "v1b")):
        return None
    aa = form == "v1b"
    body = _v1_payload(data[len(header):], 0x2B if aa else 0x0C)
    if len(body) != (15 if aa else 16):
        return None
    pair = body[0] == 0x28
    addr = int.from_bytes(body[1:3], "little")
    ident = addr & 0xF0FF
    crc2 = int.from_bytes(body[14:], "big")
    valid_outer = crc_hqx(body[:14], 0xA5BE) == crc2
    result = dict(cmd=body[0], index=(addr >> 8) & 15, tx=body[6],
                  param=body[7], args=list(body[3:6]), crc_ok=True)
    if form == "fan_short":
        # R1 has only a constant zero trailer; never claim it has a valid CRC.
        if body[8:] == bytes(8):
            result.update(profile="fanlamp_pro_v1/r1", crc_ok=None)
        elif valid_outer:
            result.update(profile="fanlamp_pro_v1/r0")
        else:
            return None
        return dict(result, id=ident)

    seed = int.from_bytes(body[10:12], "big")
    if crc_hqx(body[:12], seed ^ 0xFFFF) != int.from_bytes(body[12:14], "big"):
        return None
    if pair and int.from_bytes(body[3:5], "little") != ident:
        return None
    low = seed & 0xFF
    legacy = body[9] == (low ^ 1)
    if body[9] != low and not legacy:
        return None
    if legacy and body[8] != (low ^ 1):
        return None
    if kind == 0xFF:
        if crc2 != 0x9372 or not legacy:
            return None
        profile = {"lamp_remote": "lampsmart_pro_v1/r1", "fan_remote": "fanlamp_pro_v1/r2",
                   "fan_remote3": "fanlamp_pro_v1/r3"}[form]
    elif aa:
        if crc2 != 0xAA:
            return None
        profile = "other_v1b" if legacy else "lampsmart_pro_vi1"
    else:
        if not valid_outer:
            return None
        if body[5] == 0x83 and body[0] != 0x22:
            profile = "fanlamp_pro_v1"
        else:
            profile = "other_v1a" if legacy else "lampsmart_pro_v1"
    return dict(result, profile=profile, id=ident | ((body[8] ^ low) << 16), seed=seed)


def _v23(kind, data):
    if len(data) != 26 or not data.startswith(b"\xf0\x08") or kind not in (3, 0x16):
        return None
    payload = data[2:]
    seed = int.from_bytes(payload[-4:-2], "little")
    if crc_hqx(payload[:-2], seed ^ 0xFFFF) != int.from_bytes(payload[-2:], "little"):
        return None
    low = seed & 0xFF
    bank = (payload[1] & 3) * 32
    body = payload[:2] + bytes(
        b ^ low ^ _XOR[bank + ((low + i + 9) & 31)] for i, b in enumerate(payload[2:-4])
    )
    family = {0x0100: "lampsmart_pro", 0x0400: "fanlamp_pro"}.get(int.from_bytes(body[4:6], "little"))
    if not family:
        return None
    # A nonzero signature indicates V3. This offline parser does not verify AES.
    version = 3 if body[17:19] != b"\x00\x00" else 2
    profile = f"{family}_v{version}" + ("/r" if kind == 0x16 else "")
    return dict(profile=profile, id=int.from_bytes(body[6:10], "little"), index=body[10],
                tx=body[3], cmd=body[11], param=body[13], args=list(body[14:17]),
                prefix=body[:3].hex(), seed=seed, crc_ok=True, signature_verified=None)


def decode(data: bytes) -> dict | None:
    """Parse one complete AD stream (length, type, value). Return None on failure."""
    pos, flags, packet = 0, None, None
    while pos < len(data):
        size = data[pos]
        pos += 1
        if size == 0:
            if any(data[pos:]):
                return None
            break
        if pos + size > len(data):
            return None
        kind, payload = data[pos], data[pos + 1:pos + size]
        pos += size
        if kind == 1 and size == 2:
            flags = payload[0]
        if kind not in (0x03, 0x16, 0xFF):
            continue
        parsed = _v1(kind, payload) or _v23(kind, payload)
        if parsed:
            if packet:
                return None
            packet = dict(parsed, ad_type=kind)
    if packet is None:
        return None
    cmd = packet["cmd"]
    name = _NAMES.get(cmd, "unknown")
    if cmd == 0x21:
        mode = packet["args"][0] if "prefix" in packet else packet["param"]
        name = _STEPS.get(mode, name)
    return dict(packet, flags=flags, command=name)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description="Decode one previously saved BLE advertisement")
    cli.add_argument("hex", help="Entire AD, including lengths and types")
    args = cli.parse_args()
    try:
        raw = bytes.fromhex(args.hex.replace(":", " ").replace(".", " ").replace("-", " "))
    except ValueError:
        cli.error("Invalid hex string")
    print(json.dumps(decode(raw), sort_keys=True))
