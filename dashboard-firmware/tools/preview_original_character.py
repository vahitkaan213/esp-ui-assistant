#!/usr/bin/env python3
"""Preview all 36 extracted original-character frames in the dashboard."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageEnhance

import preview_ui

ROOT = Path(__file__).resolve().parents[1]
BG_SOURCE = ROOT / "references" / "teaviie-itchio-background.gif"
FRAME_DIR = ROOT / "assets" / "original_character" / "frames"
OUT = ROOT / "preview" / "original-character-dashboard-preview.gif"
WIDTH, HEIGHT = 480, 272


def background(frame: Image.Image) -> Image.Image:
    frame = ImageEnhance.Brightness(frame.convert("RGBA")).enhance(0.52)
    canvas = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 255))
    x = (WIDTH - frame.width) // 2
    while x < WIDTH:
        canvas.alpha_composite(frame, (x, 0))
        x += frame.width
    return canvas


font = preview_ui.load_gfx_font()
white = preview_ui.rgb565(preview_ui.read_constant("COLOR_WHITE"))
lilac = preview_ui.rgb565(preview_ui.read_constant("COLOR_LILAC"))
source = Image.open(BG_SOURCE)
backgrounds = []
for index in range(source.n_frames):
    source.seek(index)
    backgrounds.append(background(source.copy()))

characters = [
    Image.open(FRAME_DIR / f"character-frame-{index:02d}.png").convert("RGBA")
    for index in range(1, 37)
]
frames = []
for index, character in enumerate(characters):
    screen = backgrounds[index % len(backgrounds)].copy()
    screen.alpha_composite(character, (0, 0))
    preview_ui.draw_edge_fit_clock_row(screen, font, "02", 0, white)
    preview_ui.draw_edge_fit_clock_row(screen, font, "23", HEIGHT // 2, lilac)
    frames.append(screen.convert("P", palette=Image.Palette.ADAPTIVE, colors=256))

frames[0].save(OUT, save_all=True, append_images=frames[1:], duration=100, loop=0, disposal=2)
print(f"Rendered {OUT} with {len(frames)} character frames")
