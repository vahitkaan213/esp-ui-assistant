#!/usr/bin/env python3
"""Pack the transparent character frames into row-major color runs."""
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
FRAME_DIR = ROOT / "assets" / "original_character" / "frames"
HEADER = ROOT / "include" / "character_animation_rle.h"
WIDTH, HEIGHT = 240, 272


def rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


frames = sorted(FRAME_DIR.glob("character-frame-*.png"))
if len(frames) != 36:
    raise RuntimeError(f"Expected 36 character frames, found {len(frames)}")

# Pixel art uses far fewer than 256 RGB565 colors, so store palette indexes
# in the run table instead of repeating 16-bit colors.
colors = {0}
for path in frames:
    image = Image.open(path).convert("RGBA")
    for r, g, b, a in image.getdata():
        if a >= 128:
            colors.add(rgb565(r, g, b))
if len(colors) > 256:
    raise RuntimeError(f"Character palette has {len(colors)} colors")
palette = sorted(colors)
palette_index = {color: index for index, color in enumerate(palette)}

runs: list[tuple[int, int]] = []
offsets = [0]
for path in frames:
    image = Image.open(path).convert("RGBA")
    if image.size != (WIDTH, HEIGHT):
        raise RuntimeError(f"{path}: {image.size}, expected {(WIDTH, HEIGHT)}")
    pixels = image.load()
    for y in range(HEIGHT):
        last = None
        length = 0
        for x in range(WIDTH):
            r, g, b, a = pixels[x, y]
            color = 0 if a < 128 else palette_index[rgb565(r, g, b)]
            if color == last and length < 0xFFFF:
                length += 1
            else:
                if last is not None:
                    runs.append((length, last))
                last, length = color, 1
        runs.append((length, last))
    offsets.append(len(runs))

with HEADER.open("w", encoding="utf-8") as out:
    out.write("#pragma once\n#include <Arduino.h>\n\n")
    out.write("struct __attribute__((packed)) CharacterRun { uint16_t length; uint8_t color; };\n")
    out.write(f"constexpr uint16_t CHARACTER_FRAME_W = {WIDTH};\n")
    out.write(f"constexpr uint16_t CHARACTER_FRAME_H = {HEIGHT};\n")
    out.write(f"constexpr uint8_t CHARACTER_FRAME_COUNT = {len(frames)};\n")
    out.write("const uint32_t CHARACTER_FRAME_OFFSETS[CHARACTER_FRAME_COUNT + 1] PROGMEM = {\n  ")
    out.write(", ".join(str(value) for value in offsets))
    out.write("\n};\n")
    out.write(f"const uint16_t CHARACTER_PALETTE[{len(palette)}] PROGMEM = {{\n  ")
    out.write(", ".join(f"0x{color:04X}" for color in palette))
    out.write("\n};\n")
    out.write(f"const CharacterRun CHARACTER_RUNS[{len(runs)}] PROGMEM = {{\n")
    for index in range(0, len(runs), 16):
        values = ", ".join(
            f"{{{length}, {color}}}" for length, color in runs[index:index + 16]
        )
        out.write(f"  {values},\n")
    out.write("};\n")

print(f"Wrote {HEADER} ({len(runs)} runs)")
