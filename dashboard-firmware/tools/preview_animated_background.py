#!/usr/bin/env python3
"""Preview the animated reference background with the idle character and clock."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageEnhance

import preview_ui

ROOT = Path(__file__).resolve().parents[1]
BG_SOURCE = ROOT / "references" / "teaviie-itchio-background.gif"
IDLE_DIR = ROOT / "assets" / "idle"
OUT_DIR = ROOT / "preview"
FRAME_DIR = ROOT / "assets" / "dashboard_animation"
BACKGROUND_DIR = ROOT / "assets" / "dashboard_background"
WIDTH, HEIGHT = 480, 272
LEFT_W = 240
BACKGROUND_BRIGHTNESS = 0.52

STAR_POSITIONS = [
    (18, 24), (54, 74), (91, 32), (128, 104), (171, 58), (211, 21),
    (250, 91), (292, 42), (334, 112), (377, 65), (421, 30), (463, 98),
    (31, 149), (73, 212), (116, 174), (154, 244), (196, 139), (232, 225),
    (274, 164), (314, 238), (356, 188), (398, 145), (440, 224), (475, 176),
    (12, 265), (42, 118), (67, 12), (104, 230), (139, 83), (181, 194),
    (218, 113), (244, 257), (265, 18), (303, 128), (329, 216), (365, 14),
    (390, 252), (409, 101), (452, 156), (486, 47),
]


def tiled_background(frame: Image.Image) -> Image.Image:
    frame = frame.convert("RGBA")
    canvas = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 255))
    # Match the website's background-position: 50% 0 and repeat behavior.
    start_x = (WIDTH - frame.width) // 2
    while start_x > 0:
        start_x -= frame.width
    x = start_x
    while x < WIDTH:
        y = 0
        while y < HEIGHT:
            canvas.alpha_composite(frame, (x, y))
            y += frame.height
        x += frame.width
    return ImageEnhance.Brightness(canvas).enhance(BACKGROUND_BRIGHTNESS)


def add_background_details(
    image: Image.Image, font: list[int], animation_frame: int
) -> None:
    # Repeated vertical columns echo the original site's teaviie word pattern.
    text_color = (24, 3, 47, 255)
    for x in (5, 211, 417):
        for y in range(-2, HEIGHT, 13):
            preview_ui.draw_classic_text(
                image, font, "teaviie", x, y, 1, text_color
            )

    # Small dim stars stay behind the foreground; a subset softly twinkles.
    draw = ImageDraw.Draw(image)
    for index, (x, y) in enumerate(STAR_POSITIONS):
        phase = (index + animation_frame) % 4
        color = (54, 11, 98, 255) if phase else (76, 20, 138, 255)
        if index % 3 == 0:
            draw.point((x, y), fill=color)
            draw.point((x - 1, y), fill=color)
            draw.point((x + 1, y), fill=color)
            draw.point((x, y - 1), fill=color)
            draw.point((x, y + 1), fill=color)
        else:
            draw.point((x, y), fill=color)


font = preview_ui.load_gfx_font()
white = preview_ui.rgb565(preview_ui.read_constant("COLOR_WHITE"))
lilac = preview_ui.rgb565(preview_ui.read_constant("COLOR_LILAC"))
characters = [
    Image.open(IDLE_DIR / f"character-idle-frame-{i}.png").convert("RGBA")
    for i in range(1, 5)
]

source = Image.open(BG_SOURCE)
backgrounds = []
for i in range(source.n_frames):
    source.seek(i)
    backgrounds.append(tiled_background(source.copy()))

# Six frames keep the source GIF's original 150 ms timing. The character mapping
# approximates its inhale/neutral/exhale cycle in the same 900 ms preview loop.
character_sequence = [0, 0, 1, 2, 2, 3]
base_frames = []
frames = []
for index, background in enumerate(backgrounds):
    base = background.copy()
    add_background_details(base, font, index)
    base.alpha_composite(characters[character_sequence[index]], (0, 0))
    base_frames.append(base)
    screen = base.copy()
    preview_ui.draw_edge_fit_clock_row(screen, font, "02", 0, white)
    preview_ui.draw_edge_fit_clock_row(screen, font, "23", HEIGHT // 2, lilac)
    frames.append(screen)

OUT_DIR.mkdir(exist_ok=True)
FRAME_DIR.mkdir(exist_ok=True)
BACKGROUND_DIR.mkdir(exist_ok=True)
for index, frame in enumerate(base_frames, start=1):
    # Keep a clean background copy so firmware can overlay the selected
    # character animation without leaving the previous character underneath.
    background = backgrounds[index - 1].copy()
    add_background_details(background, font, index - 1)
    background.convert("RGB").save(BACKGROUND_DIR / f"background-frame-{index}.png")
    frame.convert("RGB").save(FRAME_DIR / f"dashboard-frame-{index}.png")
frames[0].save(OUT_DIR / "background-dashboard-preview.png")
gif_frames = [
    frame.convert("P", palette=Image.Palette.ADAPTIVE, colors=256) for frame in frames
]
gif_frames[0].save(
    OUT_DIR / "background-dashboard-preview.gif",
    save_all=True,
    append_images=gif_frames[1:],
    duration=150,
    loop=0,
    disposal=2,
)
print("Rendered background-dashboard-preview.png and .gif")
