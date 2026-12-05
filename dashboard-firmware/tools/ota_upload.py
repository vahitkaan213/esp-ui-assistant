#!/usr/bin/env python3
"""ESP UI v2.5 Wi-Fi firmware update (ArduinoOTA / espota).

Usage: python3 tools/ota_upload.py [--host esp-ui.local] [--bin .pio/build/jc4827w543/firmware.bin]
The password is read from include/secrets.h (OTA_PASSWORD) and never printed.
If the mDNS name does not resolve, the ESP_UI_FALLBACK_HOST address is tried.
"""
import os
import argparse
import pathlib
import re
import socket
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
ESPOTA = pathlib.Path.home() / ".platformio/packages/framework-arduinoespressif32/tools/espota.py"
FALLBACK_HOST = os.environ.get("ESP_UI_FALLBACK_HOST", "")


def password() -> str:
    text = (ROOT / "include/secrets.h").read_text()
    match = re.search(r'OTA_PASSWORD\[\]\s*=\s*"([^"]+)"', text)
    if not match:
        sys.exit("OTA_PASSWORD missing in include/secrets.h")
    return match.group(1)


def resolve(host: str) -> str:
    try:
        return socket.gethostbyname(host)
    except OSError:
        print(f"{host} did not resolve, trying {FALLBACK_HOST}", flush=True)
        return FALLBACK_HOST


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="esp-ui.local")
    ap.add_argument("--bin", default=str(ROOT / ".pio/build/jc4827w543/firmware.bin"))
    args = ap.parse_args()
    binary = pathlib.Path(args.bin)
    if not binary.is_file():
        sys.exit(f"firmware not found: {binary}")
    ip = resolve(args.host)
    print(f"OTA -> {ip} ({binary.stat().st_size} bytes)", flush=True)
    cmd = [sys.executable, str(ESPOTA), "-i", ip, "-p", "3232", "-a", password(), "-f", str(binary), "-r", "-t", "30"]
    return subprocess.call(cmd)


if __name__ == "__main__":
    sys.exit(main())
