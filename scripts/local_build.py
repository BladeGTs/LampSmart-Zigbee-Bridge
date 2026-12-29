"""Use the prepared ESP-IDF toolchain even if the workspace path contains spaces."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
cli = argparse.ArgumentParser()
cli.add_argument("--preview", action="store_true", help="Keep the current bridge binaries untouched")
output = root / ".cache/preview" if cli.parse_args().preview else root
tools = root / ".cache/native"
with tempfile.TemporaryDirectory(prefix="lamp-c6-") as temp:
    work = Path(temp)
    sdk = work / "sdk"
    sdk.symlink_to(tools, target_is_directory=True)
    # CMake resolves IDF_PATH symlinks and looks for a Git revision in parent folders.
    idf = work / "idf"
    shutil.copytree(tools / "esp-idf-5.5.2", idf, symlinks=True)
    project = work / "project"
    for folder in ("main", "scripts", ".cache/esp-lampsmart-ble"):
        shutil.copytree(root / folder, project / folder)
    for lib in ("esp-zigbee-lib", "espressif__esp-zboss-lib"):
        relative = Path(".cache/zigbee") / lib
        shutil.copytree(root / relative, project / relative)
    for name in ("CMakeLists.txt", "sdkconfig.defaults", "partitions.csv"):
        shutil.copy2(root / name, project / name)
    env = dict(os.environ, IDF_PATH=str(idf), IDF_TOOLS_PATH=str(sdk),
               IDF_PYTHON_ENV_PATH=str(sdk / "venv"), IDF_TARGET="esp32c6",
               IDF_COMPONENT_MANAGER="0", ESP_ROM_ELF_DIR=str(sdk / "rom") + "/",
               PATH=f"{sdk}/venv/bin:{sdk}/riscv32-esp-elf/bin:{os.environ['PATH']}")
    python = str(sdk / "venv/bin/python")
    subprocess.run([python, str(idf / "tools/idf.py"), "build"],
                   cwd=project, env=env, check=True)
    subprocess.run([python, "scripts/package.py"], cwd=project, env=env, check=True)
    for name in ("dist/lamp-c6-16mb.bin", "dist/lamp-c6-16mb.bin.sha256",
                 "build/lamp_c6.bin", "build/bootloader/bootloader.bin",
                 "build/partition_table/partition-table.bin", "build/flasher_args.json",
                 "build/lamp_c6.elf", "build/config/sdkconfig.h"):
        (output / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(project / name, output / name)
