#!/usr/bin/env python3
"""Build the 240x272 RGB565 character panel used by the firmware."""

from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "assets" / "character-transparent.png"
PREVIEW = ROOT / "assets" / "character-panel-preview.png"
HEADER = ROOT / "include" / "character_panel.h"

WIDTH = 240
HEIGHT = 272
BACKGROUND = (7, 0, 19, 255)


def rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


sprite = Image.open(SOURCE).convert("RGBA")
alpha_box = sprite.getchannel("A").getbbox()
if alpha_box:
    sprite = sprite.crop(alpha_box)
sprite.thumbnail((224, 258), Image.Resampling.LANCZOS)

panel = Image.new("RGBA", (WIDTH, HEIGHT), BACKGROUND)

x = (WIDTH - sprite.width) // 2
y = (HEIGHT - sprite.height) // 2
panel.alpha_composite(sprite, (x, y))
panel.convert("RGB").save(PREVIEW)

pixels = [rgb565(r, g, b) for r, g, b in panel.convert("RGB").get_flattened_data()]
with HEADER.open("w", encoding="utf-8") as out:
    out.write("#pragma once\n#include <Arduino.h>\n\n")
    out.write(f"constexpr uint16_t CHARACTER_PANEL_W = {WIDTH};\n")
    out.write(f"constexpr uint16_t CHARACTER_PANEL_H = {HEIGHT};\n")
    out.write("const uint16_t CHARACTER_PANEL[] PROGMEM = {\n")
    for pos in range(0, len(pixels), 16):
        values = ", ".join(f"0x{value:04X}" for value in pixels[pos : pos + 16])
        out.write(f"  {values},\n")
    out.write("};\n")

print(f"Wrote {PREVIEW}")
print(f"Wrote {HEADER} ({len(pixels) * 2} bytes of RGB565 data)")

