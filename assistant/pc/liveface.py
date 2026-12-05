"""Live 3D face for the ESP: runs the GPU renderer (mocap/app/live.cjs), feeds it the assistant's state,
emotion and per-sentence mouth shapes, and streams its JPEG frames to the ESP ('J' command, v1.3+ firmware).

If the renderer cannot start or the ESP stops acknowledging, nothing breaks: the ESP falls back to its SD loops.
"""
import json
import os
import struct
import subprocess
import threading
import time

import numpy as np

RENDER_DIR = os.path.expanduser('~/esp-ui-assistant/mocap/app')
VISEMES = ('aa', 'ih', 'ou', 'ee', 'oh')


def visemes_from_pcm(pcm: np.ndarray, sr: int, fps: int = 30):
    """Per-frame vowel weights from speech audio: RMS opening + three formant-band energies."""
    x = pcm.astype(np.float32) / 32768.0
    hop = sr / fps
    win = int(sr * 0.04)
    n = int(len(x) / hop) + 1
    freqs = np.fft.rfftfreq(win, 1 / sr)
    hann = np.hanning(win)
    bands = [(freqs >= a) & (freqs < b) for a, b in ((250, 800), (800, 1500), (1500, 3200))]
    rms, feats = np.zeros(n), np.zeros((n, 3))
    for i in range(n):
        c = int(i * hop)
        seg = x[max(0, c - win // 2): c + win // 2]
        seg = np.pad(seg, (0, win - len(seg)))
        spec = np.abs(np.fft.rfft(seg * hann)) ** 2
        rms[i] = np.sqrt((seg ** 2).mean())
        e = np.array([spec[b].sum() for b in bands]) + 1e-9
        feats[i] = e / e.sum()
    voiced = rms[rms > 1e-4]
    ref = np.percentile(voiced, 95) if len(voiced) else 1.0
    out, prev = [], dict.fromkeys(VISEMES, 0.0)
    for r, (lo, mid, hi) in zip(rms, feats):
        op = float(np.clip((r / ref - 0.08) / 0.75, 0, 1)) ** 0.8
        w = {'aa': mid * 1.6, 'oh': lo * mid * 3.0, 'ou': lo * 1.1 * (1 - hi), 'ee': hi * 1.3, 'ih': hi * lo * 2.2}
        order = sorted(w, key=w.get)
        tgt = dict.fromkeys(VISEMES, 0.0)
        tgt[order[-1]] = op
        tgt[order[-2]] = op * 0.35
        cur = {v: prev[v] + (tgt[v] - prev[v]) * (0.65 if tgt[v] > prev[v] else 0.45) for v in VISEMES}
        out.append({v: round(cur[v], 3) for v in VISEMES})
        prev = cur
    return {'fps': fps, 'frames': out}


class LiveFace:
    def __init__(self, link, log=print):
        self.link, self.log = link, log
        self.proc = None
        self.latest = None
        self.new_frame = threading.Event()
        self.stats = {'sent': 0, 'dropped': 0}
        self.paused = False   # e.g. while a screenshot ('D') is being read: never interleave with frames
        self._lock = threading.Lock()
        try:
            self.proc = subprocess.Popen(['node', 'live.cjs'], cwd=RENDER_DIR, stdin=subprocess.PIPE,
                                         stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        except OSError as e:
            self.log('live face: renderer not started:', e)
            return
        threading.Thread(target=self._read_frames, daemon=True).start()
        threading.Thread(target=self._read_log, daemon=True).start()
        threading.Thread(target=self._send_loop, daemon=True).start()

    @property
    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    # ---------- control ----------
    def send(self, **ctrl):
        if not self.alive:
            return
        try:
            with self._lock:
                self.proc.stdin.write((json.dumps(ctrl) + '\n').encode())
                self.proc.stdin.flush()
        except (BrokenPipeError, OSError):
            pass

    def speech(self, pcm: np.ndarray, sr: int, start_time: float):
        """Mouth shapes for one sentence; start_time = time.time() when the listener hears its first sample."""
        v = visemes_from_pcm(pcm, sr)
        v['start'] = int(start_time * 1000)
        self.send(speech=v)

    def stop_speech(self):
        self.send(speech=None)

    # ---------- frames ----------
    def _read_frames(self):
        out = self.proc.stdout
        while True:
            hdr = out.read(7)
            if len(hdr) < 7:
                self.log('live face: renderer stopped'); return
            n = struct.unpack('<I', hdr[3:])[0]
            data = out.read(n)
            if self.latest is not None:
                self.stats['dropped'] += 1      # the ESP was slower than the renderer: keep only the newest
            self.latest = data
            self.new_frame.set()

    def _read_log(self):
        for line in self.proc.stderr:
            text = line.decode(errors='replace').rstrip()
            if text.startswith('[live]'):
                self.log(text)

    def _send_loop(self):
        last_stat = time.time()
        while True:
            self.new_frame.wait(1.0)
            self.new_frame.clear()
            frame, self.latest = self.latest, None
            if frame is None or self.paused or not self.link.connected.is_set():
                continue
            if self.link.send_frame(frame):
                self.stats['sent'] += 1
            if time.time() - last_stat > 30:
                el = time.time() - last_stat
                self.log(f"live face: {self.stats['sent'] / el:.1f} fps to ESP, {self.stats['dropped']} frames skipped")
                self.stats = {'sent': 0, 'dropped': 0}; last_stat = time.time()

    def close(self):
        if self.alive:
            self.proc.kill()
