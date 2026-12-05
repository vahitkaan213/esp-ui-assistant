"""Pack render2.cjs output for firmware v1.2 (idle body loop + face-rect expressions).

Everything is premultiplied onto black (the screen background) and stored as logical
portrait RGB565:
  body_NN.spb : "SPB1" u16 w,h | w*h u16
  emo_<name>.spe : "SPE1" u16 x,y,w,h,nPatch | w*h u16 face | patches: u8 id,pad u16 x,y,w,h | w*h u16
The face rectangle is the union of everything any expression/blink/mouth variant changes.
Usage: pack_v2.py <render_out> <spr_out> [--upload]
"""
import json
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image

PATCH_IDS = {'blink1': 1, 'blink2': 2, 'mouth1': 3, 'mouth2': 4, 'mouthO': 5, 'mouthE': 6}


def load565(path):
    img = np.asarray(Image.open(path).convert('RGBA')).astype(np.float32)
    rgb = img[..., :3] * (img[..., 3:4] / 255.0)  # premultiply onto black
    rgb = np.clip(rgb + 0.5, 0, 255).astype(np.uint16)
    return ((rgb[..., 0] >> 3) << 11) | ((rgb[..., 1] >> 2) << 5) | (rgb[..., 2] >> 3), img


def bbox(mask):
    ys, xs = np.nonzero(mask)
    return (xs.min(), ys.min(), xs.max() + 1, ys.max() + 1) if len(xs) else None


def pack(src, dst):
    src, dst = Path(src), Path(dst)
    dst.mkdir(parents=True, exist_ok=True)
    man = json.loads((src / 'manifest.json').read_text())
    files = {}
    for i, name in enumerate(man['body']):
        px, _ = load565(src / name)
        h, w = px.shape
        files[f'body_{i:02d}.spb'] = b'SPB1' + struct.pack('<2H', w, h) + px.astype('<u2').tobytes()
    neutral, nraw = load565(src / 'emo_neutral_base.png')
    rect = None
    for emo, variants in man['emotions'].items():
        for v in variants:
            _, raw = load565(src / f'emo_{emo}_{v}.png')
            b = bbox(np.abs(raw - nraw).max(-1) > 12)
            if b:
                rect = b if rect is None else (min(rect[0], b[0]), min(rect[1], b[1]), max(rect[2], b[2]), max(rect[3], b[3]))
    x0, y0, x1, y1 = rect[0] - 3, rect[1] - 3, rect[2] + 3, rect[3] + 3
    print(f'face rect {x0},{y0} {x1 - x0}x{y1 - y0}')
    for emo, variants in man['emotions'].items():
        base, braw = load565(src / f'emo_{emo}_base.png')
        patches = []
        for v in variants:
            if v not in PATCH_IDS:
                continue
            vpx, vraw = load565(src / f'emo_{emo}_{v}.png')
            b = bbox(np.abs(vraw - braw).max(-1) > 10)
            if not b:
                continue
            px0, py0 = max(x0, b[0] - 2), max(y0, b[1] - 2)
            px1, py1 = min(x1, b[2] + 2), min(y1, b[3] + 2)
            patches.append((PATCH_IDS[v], px0, py0, px1 - px0, py1 - py0, vpx[py0:py1, px0:px1]))
        blob = bytearray(b'SPE1' + struct.pack('<5H', x0, y0, x1 - x0, y1 - y0, len(patches)))
        blob += base[y0:y1, x0:x1].astype('<u2').tobytes()
        for pid, x, y, w, h, px in patches:
            blob += struct.pack('<BB4H', pid, 0, x, y, w, h) + px.astype('<u2').tobytes()
        files[f'emo_{emo}.spe'] = bytes(blob)
    for name, data in files.items():
        (dst / name).write_bytes(data)
    print(f'{len(files)} files, {sum(map(len, files.values())) // 1024} KB')
    return files


if __name__ == '__main__':
    files = pack(sys.argv[1], sys.argv[2])
    if '--upload' in sys.argv:
        import time
        from esplink import EspLink
        link = EspLink(on_event=lambda e: None)
        link.connected.wait(10); time.sleep(0.3)
        t0 = time.time()
        for name, data in files.items():
            t = time.time(); link.upload(name, data); print(f'uploaded {name} {len(data) // 1024} KB in {time.time() - t:.1f}s', flush=True)
        print(f'total {time.time() - t0:.0f}s')
        link.cmd('P'); time.sleep(4)
