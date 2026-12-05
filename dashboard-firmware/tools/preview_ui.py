#!/usr/bin/env python3
"""Render the JC4827W543 UI locally without compiling or flashing the board."""

from __future__ import annotations

import argparse
import re
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "src" / "main.cpp"
FONT_SOURCE = ROOT / "lib" / "Arduino_GFX" / "src" / "font" / "glcdfont.h"
CHARACTER = ROOT / "assets" / "character-panel-preview.png"
OUTPUT_DIR = ROOT / "preview"


def read_constant(name: str) -> int:
    source = SOURCE.read_text(encoding="utf-8")
    match = re.search(
        rf"constexpr\s+(?:u?int\d+_t)\s+{re.escape(name)}\s*=\s*(0x[0-9A-Fa-f]+|-?\d+)\s*;",
        source,
    )
    if not match:
        raise RuntimeError(f"Could not read {name} from {SOURCE}")
    return int(match.group(1), 0)


def load_gfx_font() -> list[int]:
    source = FONT_SOURCE.read_text(encoding="utf-8")
    initializer = source.split("static const unsigned char font[] PROGMEM = {", 1)[1]
    initializer = initializer.split("};", 1)[0]
    values = [int(value, 16) for value in re.findall(r"0x([0-9A-Fa-f]{2})", initializer)]
    if len(values) < 256 * 5:
        raise RuntimeError(f"Incomplete Arduino_GFX font: {len(values)} bytes")
    return values


def rgb565(value: int) -> tuple[int, int, int]:
    r = (value >> 11) & 0x1F
    g = (value >> 5) & 0x3F
    b = value & 0x1F
    return (r * 255 // 31, g * 255 // 63, b * 255 // 31)


def draw_classic_text(
    image: Image.Image,
    font: list[int],
    text: str,
    cursor_x: int,
    cursor_y: int,
    scale: int,
    color: tuple[int, int, int],
) -> None:
    draw = ImageDraw.Draw(image)
    x = cursor_x
    for character in text:
        glyph = font[ord(character) * 5 : ord(character) * 5 + 5]
        for column, bits in enumerate(glyph):
            for row in range(8):
                if bits & (1 << row):
                    left = x + column * scale
                    top = cursor_y + row * scale
                    draw.rectangle(
                        (left, top, left + scale - 1, top + scale - 1), fill=color
                    )
        x += 6 * scale


def draw_clock_row(
    image: Image.Image,
    font: list[int],
    text: str,
    box_y: int,
    scale: int,
    x_offset: int,
    color: tuple[int, int, int],
) -> None:
    screen_w = image.width
    screen_h = image.height
    split_x = read_constant("SPLIT_X")
    row_h = screen_h // 2
    text_w = len(text) * 6 * scale
    text_h = 8 * scale
    cursor_x = split_x + ((screen_w - split_x - text_w) // 2) + x_offset
    cursor_y = box_y + ((row_h - text_h) // 2)
    draw_classic_text(image, font, text, cursor_x, cursor_y, scale, color)


def glyph_pixels(font: list[int], text: str) -> set[tuple[int, int]]:
    """Return the active logical pixels, cropped to the visible glyph bounds."""
    pixels: set[tuple[int, int]] = set()
    for index, character in enumerate(text):
        glyph = font[ord(character) * 5 : ord(character) * 5 + 5]
        for column, bits in enumerate(glyph):
            for row in range(8):
                if bits & (1 << row):
                    pixels.add((index * 6 + column, row))

    min_x = min(x for x, _ in pixels)
    min_y = min(y for _, y in pixels)
    return {(x - min_x, y - min_y) for x, y in pixels}


def draw_edge_fit_clock_row(
    image: Image.Image,
    font: list[int],
    text: str,
    row_top: int,
    color: tuple[int, int, int],
) -> None:
    """Fit visible pixels with a 1 px outer/right margin and square proportions."""
    pixels = glyph_pixels(font, text)
    logical_w = max(x for x, _ in pixels) + 1
    logical_h = max(y for _, y in pixels) + 1
    target_h = image.height // 2 - 2
    target_w = round(target_h * logical_w / logical_h)
    left = image.width - 1 - target_w
    top = row_top + 1
    draw = ImageDraw.Draw(image)

    for x, y in pixels:
        x0 = left + (x * target_w // logical_w)
        x1 = left + ((x + 1) * target_w // logical_w) - 1
        y0 = top + (y * target_h // logical_h)
        y1 = top + ((y + 1) * target_h // logical_h) - 1
        draw.rectangle((x0, y0, x1, y1), fill=color)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--time", default="02:23", help="Preview time as HH:MM")
    parser.add_argument("--scale", type=int, default=read_constant("CLOCK_SCALE"))
    parser.add_argument(
        "--x-offset", type=int, default=read_constant("CLOCK_X_OFFSET")
    )
    parser.add_argument("--zoom", type=int, default=3)
    parser.add_argument(
        "--edge-fit",
        action="store_true",
        help="Fit visible clock pixels 1 px from the right, top and bottom edges",
    )
    args = parser.parse_args()

    try:
        hour, minute = args.time.split(":", 1)
    except ValueError as exc:
        raise SystemExit("--time must use HH:MM") from exc
    if len(hour) != 2 or len(minute) != 2:
        raise SystemExit("--time must contain two-digit hour and minute")

    width = read_constant("SCREEN_W")
    height = read_constant("SCREEN_H")
    split_x = read_constant("SPLIT_X")
    bg = rgb565(read_constant("COLOR_BG"))
    white = rgb565(read_constant("COLOR_WHITE"))
    lilac = rgb565(read_constant("COLOR_LILAC"))
    font = load_gfx_font()

    screen = Image.new("RGB", (width, height), bg)
    character = Image.open(CHARACTER).convert("RGB")
    screen.paste(character, (0, 0))
    ImageDraw.Draw(screen).rectangle((split_x, 0, width - 1, height - 1), fill=bg)

    if args.edge_fit:
        draw_edge_fit_clock_row(screen, font, hour, 0, white)
        draw_edge_fit_clock_row(screen, font, minute, height // 2, lilac)
    else:
        draw_clock_row(screen, font, hour, 0, args.scale, args.x_offset, white)
        draw_clock_row(
            screen, font, minute, height // 2, args.scale, args.x_offset, lilac
        )

    OUTPUT_DIR.mkdir(exist_ok=True)
    name = "ui-preview-edge-fit" if args.edge_fit else "ui-preview"
    native = OUTPUT_DIR / f"{name}-480x272.png"
    zoomed = OUTPUT_DIR / f"{name}-{args.zoom}x.png"
    screen.save(native)
    screen.resize((width * args.zoom, height * args.zoom), Image.Resampling.NEAREST).save(
        zoomed
    )
    print(f"Rendered {native}")
    print(f"Rendered {zoomed}")
    print(
        f"time={hour}:{minute} scale={args.scale} x_offset={args.x_offset} "
        f"screen={width}x{height}"
    )


if __name__ == "__main__":
    main()

