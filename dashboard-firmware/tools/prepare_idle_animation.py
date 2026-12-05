#!/usr/bin/env python3
"""Prepare four fixed 240x272 frames from the generated idle sprite sheet."""
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "assets" / "idle" / "character-idle-generated-sheet.png"
OUT = ROOT / "assets" / "idle"
FRAME_W, FRAME_H = 240, 272
SOURCE_BOTTOM = 690  # halo through belly-button/waist crop
BG = (8, 0, 16, 255)

sheet = Image.open(SRC).convert("RGBA")
frames = []
for index in range(4):
    left = round(index * sheet.width / 4)
    right = round((index + 1) * sheet.width / 4)
    cell = sheet.crop((left, 0, right, min(SOURCE_BOTTOM, sheet.height)))
    scale = FRAME_H / cell.height
    resized = cell.resize((round(cell.width * scale), FRAME_H), Image.Resampling.NEAREST)
    frame = Image.new("RGBA", (FRAME_W, FRAME_H), (0, 0, 0, 0))
    frame.alpha_composite(resized, ((FRAME_W - resized.width) // 2, 0))
    frame.save(OUT / f"character-idle-frame-{index + 1}.png")
    frames.append(frame)

sprite_sheet = Image.new("RGBA", (FRAME_W * 4, FRAME_H), (0, 0, 0, 0))
for index, frame in enumerate(frames):
    sprite_sheet.alpha_composite(frame, (index * FRAME_W, 0))
sprite_sheet.save(OUT / "character-idle-spritesheet-960x272.png")

# Browser/file-manager preview on the same dark color used by the firmware.
gif_frames = []
for frame in frames:
    preview = Image.new("RGBA", frame.size, BG)
    preview.alpha_composite(frame)
    gif_frames.append(preview.convert("P", palette=Image.Palette.ADAPTIVE, colors=128))
gif_frames[0].save(
    OUT / "character-idle-preview.gif",
    save_all=True,
    append_images=gif_frames[1:],
    duration=[300, 200, 300, 200],
    loop=0,
    disposal=2,
)

dashboard_base_path = ROOT / "preview" / "ui-preview-edge-fit-480x272.png"
if dashboard_base_path.exists():
    dashboard_base = Image.open(dashboard_base_path).convert("RGBA")
    dashboard_frames = []
    for frame in frames:
        dashboard = dashboard_base.copy()
        dashboard.paste(BG, (0, 0, FRAME_W, FRAME_H))
        dashboard.alpha_composite(frame, (0, 0))
        dashboard_frames.append(
            dashboard.convert("P", palette=Image.Palette.ADAPTIVE, colors=128)
        )
    dashboard_frames[0].save(
        ROOT / "preview" / "idle-dashboard-preview.gif",
        save_all=True,
        append_images=dashboard_frames[1:],
        duration=[300, 200, 300, 200],
        loop=0,
        disposal=2,
    )

print("Created 4 frames at 240x272, sprite sheet, and animated previews")
