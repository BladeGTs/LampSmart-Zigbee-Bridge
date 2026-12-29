"""Fetch verified registry archives for the native ESP32-C6 Zigbee radio."""
from hashlib import sha256
from pathlib import Path
import subprocess
from zipfile import ZipFile

VERSION = "1.6.9"
DIGESTS = {
    "esp-zigbee-lib": "61700affd2ad275b8d7f928d46d44564a630d594145d78e50c40e357c4378fb7",
    "esp-zboss-lib": "637ad3caf2ba4a07491de12c5b3474e4a46b9686342387383ed47ed53b5afc3e",
}
root = Path(__file__).resolve().parents[1] / ".cache/zigbee"
root.mkdir(exist_ok=True, parents=True)
for name, digest in DIGESTS.items():
    archive = root / (name + ".zip")
    if not archive.is_file():
        url = (f"https://components-file.espressif.com/components/espressif/{name}/"
               f"{VERSION}/espressif__{name}-v{VERSION}.zip")
        partial = archive.with_suffix(".part")
        subprocess.run(["curl", "-fsSL", "--retry", "2", "-o", str(partial), url], check=True)
        if sha256(partial.read_bytes()).hexdigest() != digest:
            raise SystemExit(f"Unexpected download for {name}")
        partial.replace(archive)
    if sha256(archive.read_bytes()).hexdigest() != digest:
        raise SystemExit(f"Invalid archive {archive}")
    dest = root / ("espressif__esp-zboss-lib" if name == "esp-zboss-lib" else name)
    with ZipFile(archive) as z:
        for path in z.namelist():
            if not path.startswith("lib/") or path.startswith("lib/esp32c6/"):
                z.extract(path, dest)
    print(f"{name} {VERSION} OK")
