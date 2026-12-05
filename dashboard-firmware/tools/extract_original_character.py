#!/usr/bin/env python3
"""Extract the original character from every frame of the supplied GIF."""
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "assets" / "original_character" / "original-source.gif"
OUT = ROOT / "assets" / "original_character"
FRAME_DIR = OUT / "frames"
FRAME_W, FRAME_H = 240, 272

# The character occupies the left artwork window and is fully visible through
# the feet before the neighboring UI window begins.
CROP = (700, 260, 1900, 2000)
DOWNSAMPLE = 4
# Small detached hair locks can be separate connected components after
# downsampling. Keep them while still dropping isolated background specks.
MIN_COMPONENT = 300


def character_cutout(image: Image.Image) -> Image.Image:
    source = image.convert("RGB").crop(CROP)
    small = source.resize(
        (source.width // DOWNSAMPLE, source.height // DOWNSAMPLE),
        Image.Resampling.NEAREST,
    )
    width, height = small.size
    pixels = small.load()
    mask = bytearray(width * height)
    for y in range(height):
        for x in range(width):
            r, g, b = pixels[x, y]
            # Background and faint text are near-black; character pixels are
            # substantially brighter purple/pink/white.
            if r > 55 or b > 100:
                mask[y * width + x] = 1

    # The darkest hair shading can be separated from its brighter outline by
    # a pixel or two after downsampling. Grow the bright mask locally so those
    # attached locks remain part of the character without pulling in distant
    # stars or the decorative planet near the halo.
    for _ in range(2):
        expanded = bytearray(mask)
        for y in range(height):
            for x in range(width):
                if not mask[y * width + x]:
                    for nx, ny in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
                        if 0 <= nx < width and 0 <= ny < height and mask[ny * width + nx]:
                            expanded[y * width + x] = 1
                            break
        mask = expanded

    seen = bytearray(width * height)
    keep = bytearray(width * height)
    for start_y in range(height):
        for start_x in range(width):
            start = start_y * width + start_x
            if not mask[start] or seen[start]:
                continue
            stack = [start]
            seen[start] = 1
            component = []
            while stack:
                index = stack.pop()
                component.append(index)
                y, x = divmod(index, width)
                for nx, ny in (
                    (x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1),
                    (x - 1, y - 1), (x + 1, y - 1),
                    (x - 1, y + 1), (x + 1, y + 1),
                ):
                    if 0 <= nx < width and 0 <= ny < height:
                        neighbor = ny * width + nx
                        if mask[neighbor] and not seen[neighbor]:
                            seen[neighbor] = 1
                            stack.append(neighbor)
            xs = [index % width for index in component]
            ys = [index // width for index in component]
            component_min_x, component_max_x = min(xs), max(xs)
            component_min_y, component_max_y = min(ys), max(ys)
            # The wider full-body crop also contains the candy and a piece of
            # the title. They are isolated from the character and sit at the
            # extreme edges, so discard those components.
            edge_decoration = (
                component_max_x < width * 0.15 and component_min_y < height * 0.2
            ) or component_min_x > width * 0.88
            if len(component) >= MIN_COMPONENT and not edge_decoration:
                for index in component:
                    keep[index] = 1

    # The source artwork has a bright horizontal window sill below the feet;
    # remove its thin bottom band while retaining the complete character.
    for y in range(max(0, height - 40), height):
        for x in range(width):
            keep[y * width + x] = 0

    cutout = Image.new("RGBA", source.size, (0, 0, 0, 0))
    output = cutout.load()
    source_pixels = source.load()
    for y in range(source.height):
        for x in range(source.width):
            sample_x = min(x // DOWNSAMPLE, width - 1)
            sample_y = min(y // DOWNSAMPLE, height - 1)
            if keep[sample_y * width + sample_x]:
                output[x, y] = (*source_pixels[x, y], 255)
    return cutout


source = Image.open(SOURCE)
FRAME_DIR.mkdir(parents=True, exist_ok=True)
frames = []
durations = []
cutouts = []
for index in range(source.n_frames):
    source.seek(index)
    cutouts.append(character_cutout(source))
    durations.append(source.info.get("duration", 100))

all_boxes = [cutout.getchannel("A").getbbox() for cutout in cutouts]
if any(box is None for box in all_boxes):
    raise RuntimeError("At least one frame contains no character pixels")
left = min(box[0] for box in all_boxes)
top = min(box[1] for box in all_boxes)
right = max(box[2] for box in all_boxes)
bottom = max(box[3] for box in all_boxes)
visible_box = (left, top, right, bottom)

for index, cutout in enumerate(cutouts):
    # One shared crop keeps every frame at the same scale and prevents a
    # single blink/hair frame from appearing to zoom.
    visible = cutout.crop(visible_box)
    scale = (FRAME_H - 2) / visible.height
    resized = visible.resize(
        (round(visible.width * scale), FRAME_H - 2), Image.Resampling.NEAREST
    )
    panel = Image.new("RGBA", (FRAME_W, FRAME_H), (0, 0, 0, 0))
    panel.alpha_composite(resized, ((FRAME_W - resized.width) // 2, 1))
    panel.save(FRAME_DIR / f"character-frame-{index + 1:02d}.png")
    frames.append(panel)

sheet = Image.new("RGBA", (FRAME_W * len(frames), FRAME_H), (0, 0, 0, 0))
for index, frame in enumerate(frames):
    sheet.alpha_composite(frame, (index * FRAME_W, 0))
sheet.save(OUT / "character-spritesheet-36x-240x272.png")

preview_rgba = []
for frame in frames:
    preview = Image.new("RGBA", frame.size, (8, 0, 16, 255))
    preview.alpha_composite(frame)
    preview_rgba.append(preview.convert("RGB"))
palette_atlas = Image.new("RGB", (FRAME_W, FRAME_H * len(preview_rgba)))
for index, preview in enumerate(preview_rgba):
    palette_atlas.paste(preview, (0, index * FRAME_H))
palette = palette_atlas.quantize(colors=256, method=Image.Quantize.MEDIANCUT)
preview_frames = [frame.quantize(palette=palette) for frame in preview_rgba]
preview_frames[0].save(
    OUT / "character-36-frame-preview.gif",
    save_all=True,
    append_images=preview_frames[1:],
    duration=durations,
    loop=0,
    disposal=2,
)

# A compact transparent GIF is useful for firmware decoders. Index 0 is
# reserved for transparency; visible pixels use one shared palette.
transparent_rgb = []
for frame in frames:
    canvas = Image.new("RGB", frame.size, (0, 0, 0))
    canvas.paste(frame.convert("RGB"), mask=frame.getchannel("A"))
    transparent_rgb.append(canvas)
transparent_atlas = Image.new("RGB", (FRAME_W, FRAME_H * len(transparent_rgb)), (0, 0, 0))
for index, frame in enumerate(transparent_rgb):
    transparent_atlas.paste(frame, (0, index * FRAME_H))
transparent_palette = transparent_atlas.quantize(colors=256, method=Image.Quantize.MEDIANCUT)
palette_data = transparent_palette.getpalette()
transparent_index = min(
    range(256),
    key=lambda index: sum(channel * channel for channel in palette_data[index * 3:index * 3 + 3]),
)
transparent_frames = []
for source_frame, rgb_frame in zip(frames, transparent_rgb):
    paletted = rgb_frame.quantize(palette=transparent_palette)
    paletted_pixels = paletted.load()
    alpha = source_frame.getchannel("A")
    for y in range(FRAME_H):
        for x in range(FRAME_W):
            if alpha.getpixel((x, y)) == 0:
                paletted_pixels[x, y] = transparent_index
    transparent_frames.append(paletted)
transparent_frames[0].save(
    OUT / "character-36-frame-transparent.gif",
    save_all=True,
    append_images=transparent_frames[1:],
    duration=durations,
    loop=0,
    disposal=2,
    transparency=transparent_index,
)
(OUT / "README.md").write_text(
    "# Original character extraction\n\n"
    f"Source: `{SOURCE.name}`\n"
    f"Frames: {len(frames)} at {FRAME_W}x{FRAME_H}, durations: {sorted(set(durations))} ms\n"
    "The frame images are transparent and cropped to the halo-through-waist view.\n",
    encoding="utf-8",
)
print(f"Extracted {len(frames)} frames at {FRAME_W}x{FRAME_H}")
