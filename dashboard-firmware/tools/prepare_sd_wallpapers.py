#!/usr/bin/env python3
"""Prepare wallpapers for the ESP SD card: 480x272 baseline JPEG, upright.

Usage: prepare_sd_wallpapers.py SOURCE_DIR OUT_DIR
Writes OUT_DIR/NN.jpg and OUT_DIR/index.txt (NN.jpg <TAB> original name).
Exact duplicate files are skipped. Dimming is done on the ESP, not here.
"""
import hashlib
import os
import sys

from PIL import Image, ImageOps

W, H = 480, 272
# Sideways source images: degrees for Image.rotate (positive = counter-clockwise).
ROTATE = {"_ (1).jpeg": 90, "_.jpeg": 90, "pinterest_ hezzprice.jpeg": -90}
# Real portrait art that would lose its subject when cropped: letterbox on black.
CONTAIN = {"Arduino Wallpaper.jpeg"}
EXTS = (".jpg", ".jpeg", ".png", ".webp", ".bmp")


def main(src, out):
    os.makedirs(out, exist_ok=True)
    seen, index, n = set(), [], 0
    for name in sorted(os.listdir(src)):
        path = os.path.join(src, name)
        if not name.lower().endswith(EXTS) or not os.path.isfile(path):
            continue
        digest = hashlib.md5(open(path, "rb").read()).hexdigest()
        if digest in seen:
            continue
        seen.add(digest)
        im = ImageOps.exif_transpose(Image.open(path)).convert("RGB")
        if name in ROTATE:
            im = im.rotate(ROTATE[name], expand=True)
        if name in CONTAIN:
            canvas = Image.new("RGB", (W, H), "black")
            im.thumbnail((W, H), Image.Resampling.LANCZOS)
            canvas.paste(im, ((W - im.width) // 2, (H - im.height) // 2))
            im = canvas
        else:
            im = ImageOps.fit(im, (W, H), Image.Resampling.LANCZOS)
        n += 1
        target = f"{n:02d}.jpg"
        # Baseline (non-progressive) JPEG: required by the ESP32 JPEG decoder.
        im.save(os.path.join(out, target), "JPEG", quality=92, progressive=False, subsampling=2)
        index.append(f"{target}\t{name}")
    with open(os.path.join(out, "index.txt"), "w") as f:
        f.write("\n".join(index) + "\n")
    print(f"{n} wallpapers -> {out}")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
