#!/usr/bin/env python3
"""Stream pre-rendered 272x480 JPEG frames to the ESP UI (firmware v1.3 'J' command), audio on the PC.

Usage: stream_jpeg.py FRAMES_DIR [--audio track.wav] [--fps 24] [--loops 1]
Frames are sent on a wall clock (audio-synced); if the ESP falls behind, late frames are skipped.
Prints real throughput: decode ms, ESP frame ms, delivered fps, skipped frames.
Only for the ESP UI (the ESP UI board); never the Xiaozhi microphone.
"""
import argparse, glob, os, statistics, subprocess, time
import serial

PORT = '/dev/serial/by-id/usb-Espressif_Systems_ESP_UI_Touch_Keyboard_XXXXXXXXXXXX-if00'

ap = argparse.ArgumentParser()
ap.add_argument('frames')
ap.add_argument('--audio')
ap.add_argument('--fps', type=float, default=24)
ap.add_argument('--loops', type=int, default=1)
ap.add_argument('--audio-delay', type=float, default=0.0, help='seconds to delay video vs. audio (Bluetooth ~0.25)')
a = ap.parse_args()

# Opening the port can reboot the ESP (it drops off USB for a moment): reopen until a CFG line
# with the real rotation comes back.
rot, s = None, None
for _ in range(40):
    try:
        if s is None:
            s = serial.Serial(PORT, 115200, timeout=0.5)
        s.write(b'?\n')
        for line in s.read(4000).decode('utf8', 'replace').splitlines():
            if line.startswith('CFG') and 'rot=' in line:
                rot = 3 if 'rot=3' in line else 1
        if rot:
            break
    except (serial.SerialException, OSError):
        try:
            s and s.close()
        except Exception:
            pass
        s = None
    time.sleep(0.4)
if not rot:
    raise SystemExit('ESP did not answer (firmware v1.3?)')
s.timeout = 1
# Pre-rotate to the panel's physical 480x272 so the ESP only copies rows (rot 3: 90° CCW, rot 1: 90° CW).
cache = os.path.join(a.frames, f'phys_rot{rot}')
files = sorted(glob.glob(os.path.join(a.frames, '*.jpg')))
if not os.path.isdir(cache) or len(os.listdir(cache)) != len(files):
    os.makedirs(cache, exist_ok=True)
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', os.path.join(a.frames, 'f_%05d.jpg'),
                    '-vf', 'transpose=2' if rot == 3 else 'transpose=1', '-q:v', '4',
                    os.path.join(cache, 'f_%05d.jpg')], check=True)
frames = [open(f, 'rb').read() for f in sorted(glob.glob(os.path.join(cache, '*.jpg')))]
print(f'{len(frames)} frames (rot {rot}), avg {sum(map(len, frames)) / len(frames) / 1024:.1f} KB')


def wait_ok():
    while True:
        line = s.readline().decode('utf8', 'replace').strip()
        if not line:
            return None
        if line.startswith('JOK'):
            _, dec, tot = line.split()
            return int(dec), int(tot)
        if line.startswith('JERR'):
            print(line); return None


for loop in range(a.loops):
    dec, tot, sent, skipped, xfer = [], [], 0, 0, []
    player = subprocess.Popen(['pw-play', a.audio]) if a.audio else None
    t0 = time.monotonic() + a.audio_delay
    i = 0; inflight = False
    while i < len(frames):
        due = t0 + i / a.fps
        now = time.monotonic()
        if now < due:
            time.sleep(due - now)
        elif now - due > 1.5 / a.fps:           # behind: jump to the frame for "now"
            j = int((now - t0) * a.fps)
            skipped += j - i; i = j
            if i >= len(frames):
                break
        ts = time.monotonic()
        s.write(b'\nJ %d\n' % len(frames[i]) + frames[i])
        if inflight:                      # one frame in flight: wait for the previous ack only
            r = wait_ok()
            if r:
                dec.append(r[0] / 1000); tot.append(r[1] / 1000); xfer.append((time.monotonic() - ts) * 1000)
        inflight = True
        sent += 1; i += 1
    if inflight: wait_ok()
    el = time.monotonic() - t0
    if player:
        player.wait()
    print(f'loop {loop + 1}: shown {sent} in {el:.1f}s = {sent / el:.1f} fps, skipped {skipped}; '
          f'decode {statistics.median(dec):.1f} ms, ESP total {statistics.median(tot):.1f} ms, '
          f'PC wait {statistics.median(xfer):.1f} ms (median)')
s.close()
