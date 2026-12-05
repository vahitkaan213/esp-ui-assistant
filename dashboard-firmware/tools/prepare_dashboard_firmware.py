#!/usr/bin/env python3
"""Convert six composed 480x272 dashboard frames to an RGB565 header."""
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
FRAME_DIR = ROOT / "assets" / "dashboard_background"
HEADER = ROOT / "include" / "dashboard_animation_frames.h"
WIDTH, HEIGHT, FRAME_COUNT = 480, 272, 6


def rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


frames = []
for index in range(1, FRAME_COUNT + 1):
    image = Image.open(FRAME_DIR / f"background-frame-{index}.png").convert("RGB")
    if image.size != (WIDTH, HEIGHT):
        raise RuntimeError(f"Frame {index}: {image.size}, expected {(WIDTH, HEIGHT)}")
    frames.append([rgb565(*pixel) for pixel in image.get_flattened_data()])

with HEADER.open("w", encoding="utf-8") as out:
    out.write("#pragma once\n#include <Arduino.h>\n\n")
    out.write(f"constexpr uint16_t DASHBOARD_FRAME_W = {WIDTH};\n")
    out.write(f"constexpr uint16_t DASHBOARD_FRAME_H = {HEIGHT};\n")
    out.write(f"constexpr uint8_t DASHBOARD_FRAME_COUNT = {FRAME_COUNT};\n")
    out.write(
        f"const uint16_t DASHBOARD_FRAMES[{FRAME_COUNT}][{WIDTH * HEIGHT}] PROGMEM = {{\n"
    )
    for frame in frames:
        out.write("  {\n")
        for pos in range(0, len(frame), 16):
            values = ", ".join(f"0x{value:04X}" for value in frame[pos:pos + 16])
            out.write(f"    {values},\n")
        out.write("  },\n")
    out.write("};\n")

print(f"Wrote {HEADER} ({FRAME_COUNT * WIDTH * HEIGHT * 2} bytes RGB565 background)")
