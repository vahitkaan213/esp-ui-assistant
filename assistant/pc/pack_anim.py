#!/usr/bin/env python3
"""Pack pre-rotated 480x272 JPEG frames into one SD file the ESP plays on its own (firmware v1.4+).

MJP2 (state loops): b'MJP2', u16 fps, u16 count, u8 rot, u8 nseg, 2 pad,
  nseg x (char name[8], u16 start, u16 len), u32 offsets[count + 1] (from file start), JPEG data.
  Segment names the firmware knows: idle, listen, think, speak.
Usage: pack_anim.py OUT.mjp --fps 12 --rot 3 idle=DIR listen=DIR think=DIR speak=DIR
(JPEGs in each DIR must already be rotated to the panel's physical 480x272.)
"""
import argparse, glob, os, struct
ap = argparse.ArgumentParser(); ap.add_argument('out'); ap.add_argument('segs', nargs='+')
ap.add_argument('--fps', type=int, default=12); ap.add_argument('--rot', type=int, default=3)
a = ap.parse_args()
frames, segs = [], []
for sd in a.segs:
    name, d = sd.split('=', 1)
    fr = [open(f, 'rb').read() for f in sorted(glob.glob(os.path.join(d, '*.jpg')))]
    segs.append((name.encode()[:8].ljust(8, b'\0'), len(frames), len(fr))); frames += fr
head = 12 + 12 * len(segs) + 4 * (len(frames) + 1)
offs, pos = [], head
for f in frames:
    offs.append(pos); pos += len(f)
offs.append(pos)
with open(a.out, 'wb') as o:
    o.write(b'MJP2' + struct.pack('<HHBB2x', a.fps, len(frames), a.rot, len(segs)))
    for n, st, ln in segs: o.write(n + struct.pack('<HH', st, ln))
    o.write(struct.pack(f'<{len(offs)}I', *offs))
    for f in frames: o.write(f)
print(f'{len(frames)} frames in {len(segs)} segments {[(n.rstrip(b"\0").decode(), l) for n, _, l in segs]}, {pos / 1e6:.2f} MB')
