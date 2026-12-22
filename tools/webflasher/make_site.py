#!/usr/bin/env python3
"""Assemble the web flasher from a finished ESP-IDF build.

usage: make_site.py BUILD_DIR SITE_DIR --version VERSION   (needs esptool)
"""
import argparse
import json
import shutil
import subprocess
import sys
from pathlib import Path

CHIP_FAMILIES = {"esp32p4": "ESP32-P4"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("build", type=Path)
    ap.add_argument("site", type=Path)
    ap.add_argument("--version", required=True)
    args = ap.parse_args()

    flash = json.loads((args.build / "flasher_args.json").read_text())
    chip = flash["extra_esptool_args"]["chip"]
    files = sorted((int(offset, 0), args.build / name)
                   for offset, name in flash["flash_files"].items())

    firmware = args.site / "firmware"
    firmware.mkdir(parents=True, exist_ok=True)
    shutil.copy(Path(__file__).parent / "index.html", args.site)

    # The browser writes separate parts: a merged image would overwrite the
    # settings (nvs), which lie between the partition table and the app.
    parts = []
    for offset, path in files:
        shutil.copy(path, firmware)
        parts.append({"path": f"firmware/{path.name}", "offset": offset})

    manifest = {
        "name": "TabAmp",
        "version": args.version,
        "new_install_prompt_erase": True,
        "new_install_improv_wait_time": 0,  # no Improv Wi-Fi setup in this firmware
        "builds": [{"chipFamily": CHIP_FAMILIES[chip], "parts": parts}],
    }
    (args.site / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

    # One image for esptool, to be written at 0x0
    subprocess.run(
        [sys.executable, "-m", "esptool", "--chip", chip, "merge-bin",
         "-o", str(firmware / "tabamp-merged.bin"), *flash["write_flash_args"],
         *(arg for offset, path in files for arg in (hex(offset), str(path)))],
        check=True)


if __name__ == "__main__":
    main()
