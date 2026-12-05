#!/usr/bin/env python3
"""Convert the four 240x272 idle PNG frames to an RGB565 firmware header."""
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
ASSET_DIR = ROOT / "assets" / "idle"
HEADER = ROOT / "include" / "character_idle_frames.h"
WIDTH, HEIGHT, FRAME_COUNT = 240, 272, 4
BACKGROUND = (7, 0, 19, 255)


def rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


all_frames = []
for index in range(1, FRAME_COUNT + 1):
    source = Image.open(ASSET_DIR / f"character-idle-frame-{index}.png").convert("RGBA")
    if source.size != (WIDTH, HEIGHT):
        raise RuntimeError(f"Frame {index} is {source.size}, expected {(WIDTH, HEIGHT)}")
    panel = Image.new("RGBA", (WIDTH, HEIGHT), BACKGROUND)
    panel.alpha_composite(source)
    all_frames.append(
        [rgb565(r, g, b) for r, g, b in panel.convert("RGB").get_flattened_data()]
    )

with HEADER.open("w", encoding="utf-8") as out:
    out.write("#pragma once\n#include <Arduino.h>\n\n")
    out.write(f"constexpr uint16_t CHARACTER_IDLE_W = {WIDTH};\n")
    out.write(f"constexpr uint16_t CHARACTER_IDLE_H = {HEIGHT};\n")
    out.write(f"constexpr uint8_t CHARACTER_IDLE_FRAME_COUNT = {FRAME_COUNT};\n")
    out.write(
        f"const uint16_t CHARACTER_IDLE_FRAMES[{FRAME_COUNT}][{WIDTH * HEIGHT}] PROGMEM = {{\n"
    )
    for frame in all_frames:
        out.write("  {\n")
        for pos in range(0, len(frame), 16):
            values = ", ".join(f"0x{value:04X}" for value in frame[pos : pos + 16])
            out.write(f"    {values},\n")
        out.write("  },\n")
    out.write("};\n")

print(f"Wrote {HEADER} ({FRAME_COUNT * WIDTH * HEIGHT * 2} bytes RGB565)")
