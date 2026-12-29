"""Combine the bootloader, partition table and app using the ESP-IDF build layout."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

build = Path("build")
layout = json.loads((build / "flasher_args.json").read_text())
if layout["extra_esptool_args"]["chip"] != "esp32c6":
    raise ValueError("This project requires an ESP32-C6 build")
if layout["flash_settings"]["flash_size"] != "16MB":
    raise ValueError("Unexpected flash size")
parts = sorted((int(k, 0), v) for k, v in layout["flash_files"].items())
if len(parts) != 3 or parts[0][0] != 0 or parts[-1][1] != "lamp_c6.bin":
    raise ValueError(f"Unexpected factory layout: {parts}")
tool = [sys.executable, "-m", "esptool", "--chip", "esp32c6"]
for _, file in (parts[0], parts[-1]):
    subprocess.run([*tool, "image_info", "--version", "2", file], cwd=build, check=True)
output = Path("dist/lamp-c6-16mb.bin")
output.parent.mkdir(exist_ok=True)
merged = build / output.name
args = [item for offset, file in parts for item in (hex(offset), file)]
subprocess.run([*tool, "merge_bin", "-o", output.name, *args], cwd=build, check=True)
data = merged.read_bytes()
for offset, file in parts:
    blob = (build / file).read_bytes()
    if not blob or data[offset:offset + len(blob)] != blob:
        raise ValueError(f"Image mismatch at {offset:#x}: {file}")
    print(f"{offset:#08x}  {len(blob):7d} bytes  {file}")
merged.replace(output)
checksum = f"{hashlib.sha256(data).hexdigest()}  {output.name}\n"
output.with_suffix(".bin.sha256").write_text(checksum)
print(checksum, end="")
