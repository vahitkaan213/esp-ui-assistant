#!/usr/bin/env python3
"""Create the dim RGB565 photo and a matching horizontal clock preview."""
from pathlib import Path
from PIL import Image, ImageOps, ImageEnhance, ImageDraw
import preview_ui

ROOT = Path(__file__).resolve().parents[1]
im = Image.open(ROOT / 'assets/photo-clock-source.jpg').convert('RGB')
im = ImageOps.fit(im, (480, 272), method=Image.Resampling.LANCZOS)
im = ImageEnhance.Brightness(im).enhance(0.25)
values = [((r & 248) << 8) | ((g & 252) << 3) | (b >> 3)
          for r, g, b in im.get_flattened_data()]
with (ROOT / 'include/photo_background.h').open('w') as out:
    out.write('#pragma once\n#include <Arduino.h>\nconst uint16_t PHOTO_BACKGROUND[130560] PROGMEM = {\n')
    for i in range(0, len(values), 16):
        out.write(','.join(f'0x{v:04X}' for v in values[i:i+16]) + ',\n')
    out.write('};\n')
im = Image.new('RGB', (480, 272))
im.putdata([preview_ui.rgb565(v) for v in values])
im.save(ROOT / 'assets/photo-clock-dim.png')
font = preview_ui.load_gfx_font()
pixels = preview_ui.glyph_pixels(font, '1428')
x0, y0 = min(x for x,y in pixels), min(y for x,y in pixels)
w = max(x for x,y in pixels) - x0 + 1
h = max(y for x,y in pixels) - y0 + 1
tw = min(478, 270*w//h)
th = (tw*h+w//2)//w
left, top = (480-tw)//2, (272-th)//2
draw = ImageDraw.Draw(im)
for x,y in pixels:
    x, y = x-x0, y-y0
    draw.rectangle((left+x*tw//w, top+y*th//h,
                    left+(x+1)*tw//w-1, top+(y+1)*th//h-1), fill='white')
im.save(ROOT / 'preview/photo-clock-480x272.png')
im.resize((960,544), Image.Resampling.NEAREST).save(ROOT / 'preview/photo-clock-2x.png')
