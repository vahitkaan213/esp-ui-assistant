"""Pack rendered character PNGs (render.cjs output) into ESP sprite files and upload them.

Per emotion: base RGB565 + 8-bit alpha, plus small RGB565 patches for blink/mouth variants
(only the rectangle that differs from the base). Usage:
  pack_sprites.py <render_out_dir> <spr_out_dir> [--upload]
"""
import json
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image

PATCH_IDS = {'blink1': 1, 'blink2': 2, 'mouth1': 3, 'mouth2': 4, 'mouthO': 5, 'mouthE': 6}


def to565(rgb):
    r, g, b = (rgb[..., i].astype(np.uint16) for i in range(3))
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def load(path):
    img = np.asarray(Image.open(path).convert('RGBA'))
    a = img[..., 3:4].astype(np.float32) / 255.0
    # Un-premultiply guard: keep colour of semi-transparent edges (alpha blended on the ESP).
    return img[..., :3], img[..., 3]


def pack(render_dir, out_dir):
    render_dir, out_dir = Path(render_dir), Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    manifest = json.loads((render_dir / 'manifest.json').read_text())
    emotions = sorted({f['emotion'] for f in manifest['frames']}, key=lambda e: [f['emotion'] for f in manifest['frames']].index(e))
    files = {}
    for emo in emotions:
        rgb, alpha = load(render_dir / f'{emo}_base.png')
        h, w = alpha.shape
        base565 = to565(rgb)
        patches = []
        for variant, pid in PATCH_IDS.items():
            path = render_dir / f'{emo}_{variant}.png'
            if not path.exists():
                continue
            vrgb, valpha = load(path)
            diff = (np.abs(vrgb.astype(int) - rgb.astype(int)).max(-1) > 10) & (valpha > 200)
            ys, xs = np.nonzero(diff)
            if len(xs) < 4:
                continue
            x0, x1 = max(0, xs.min() - 2), min(w, xs.max() + 3)
            y0, y1 = max(0, ys.min() - 2), min(h, ys.max() + 3)
            patches.append((pid, x0, y0, x1 - x0, y1 - y0, to565(vrgb[y0:y1, x0:x1])))
        blob = bytearray(b'SPR1' + struct.pack('<4H', w, h, len(patches), 0))
        blob += base565.astype('<u2').tobytes() + alpha.astype(np.uint8).tobytes()
        for pid, x, y, pw, ph, px in patches:
            blob += struct.pack('<BB4H', pid, 0, x, y, pw, ph) + px.astype('<u2').tobytes()
        name = f'{emo}.spr'
        (out_dir / name).write_bytes(blob)
        files[name] = bytes(blob)
        print(f'{name}: {w}x{h}, {len(patches)} patches, {len(blob)//1024} KB', flush=True)
    return files


if __name__ == '__main__':
    files = pack(sys.argv[1], sys.argv[2])
    if '--upload' in sys.argv:
        import time
        from esplink import EspLink
        link = EspLink(on_event=lambda e: print('ESP:', e))
        link.connected.wait(10); time.sleep(0.3)
        for name, data in files.items():
            t = time.time(); link.upload(name, data); print(f'uploaded {name} in {time.time()-t:.1f}s', flush=True)
        link.cmd('P'); time.sleep(3)
