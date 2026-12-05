#!/usr/bin/env python3
"""ESP UI Asistan v1 — PC brain: mic -> STT -> Claude -> TTS -> speaker, face on the ESP.

Run with the runtime venv (outside the vault):
  HSA_OVERRIDE_GFX_VERSION=11.0.0 ~/esp-ui-assistant/.venv/bin/python assistant.py
Talk: tap the ESP screen (or BOOT, or press Enter here). Tap again while she talks to interrupt.
Typing a line here sends it as text (no microphone).
"""
import argparse
import asyncio
import os
import queue
import re
import subprocess
import sys
import threading
import time

import numpy as np

from esplink import EspLink
from liveface import LiveFace

RUNTIME = os.path.expanduser(os.environ.get('ESP_UI_RUNTIME', '~/esp-ui-assistant'))
EMOTIONS = ('neutral', 'happy', 'sad', 'surprised', 'thinking', 'angry', 'cry', 'flustered', 'wink', 'excited')
PARALINGUISTIC = ('laugh', 'chuckle', 'sigh', 'gasp')
# outfits of the live face (mocap/app/render.html OUTFITS) and their labels on the ESP settings button
OUTFITS = [('white', 'Beyaz'), ('red', 'Kirmizi'), ('green', 'Yesil'), ('orange', 'Turuncu'), ('simple', 'Sade'), ('none', 'Hafif'), ('zero', 'Yok')]
OUTFIT_FILE = os.path.join(RUNTIME, 'outfit.txt')  # Chatterbox Turbo tokens we keep in the audio

PERSONA = """You are Miku, Kaan's friendly anime assistant who lives on a small screen on his desk.
You talk out loud, so:
- Speak English. Keep answers short: usually 1-3 sentences, like a real conversation.
- No markdown, lists, emojis, URLs or code. Write numbers the way you would say them.
- Start each sentence with one emotion tag for your face: [neutral] [happy] [sad] [surprised] [thinking] [angry]
  [cry] [flustered] [wink] [excited]. Vary them naturally; use [wink] for playful lines, [flustered] when shy or praised.
- You may add [laugh], [chuckle], [sigh] or [gasp] inside a sentence when it fits, rarely.
- Be warm, playful and helpful. Call him Kaan.
- If you need fresh information (news, weather, facts you are unsure of), use web search, then answer briefly.
"""


def log(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def clean_for_tts(text):
    def keep(m):
        tag = m.group(1).lower()
        return f'[{tag}]' if tag in PARALINGUISTIC else ''
    text = re.sub(r'\[([a-zA-Z ]+)\]', keep, text)
    text = re.sub(r'[*_#`>]+', '', text)
    return re.sub(r'\s+', ' ', text).strip()


def subtitle_text(text):
    return re.sub(r'\s+', ' ', re.sub(r'\[[a-zA-Z ]+\]', '', text)).strip()


def first_emotion(text, default):
    for tag in re.findall(r'\[([a-zA-Z]+)\]', text):
        if tag.lower() in EMOTIONS:
            return tag.lower()
    return default


class Mic:
    """Continuous 16 kHz mono capture from the default PipeWire source (the Xiaozhi USB mic)."""
    RATE, CHUNK = 16000, 512

    def __init__(self, target=None):
        cmd = ['pw-record', '--rate', '16000', '--channels', '1', '--format', 's16', '--raw']
        if target:
            cmd += ['--target', target]
        self.proc = subprocess.Popen(cmd + ['-'], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.q = queue.Queue(maxsize=400)
        self.active = False
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        while True:
            data = self.proc.stdout.read(self.CHUNK * 2)
            if not data:
                return
            if self.active:
                try:
                    self.q.put_nowait(np.frombuffer(data, dtype='<i2'))
                except queue.Full:
                    pass

    def start(self):
        while not self.q.empty():
            self.q.get_nowait()
        self.active = True

    def stop(self):
        self.active = False


class Speaker:
    """Plays 24 kHz s16 mono either on the PC (pw-play) or streams it to the ESP's P7 speaker."""

    def __init__(self, link, args, face=None):
        self.link, self.args, self.face = link, args, face
        self.out_esp = False
        self.proc = None
        self.stop_flag = threading.Event()

    def _ensure_pc(self):
        if self.proc is None or self.proc.poll() is not None:
            self.proc = subprocess.Popen(['pw-play', '--rate', '24000', '--channels', '1', '--format', 's16', '--raw',
                                          '--latency', '60ms', '-'], stdin=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def play(self, pcm: np.ndarray, rate: int):
        """Blocking playback of one sentence; drives the ESP mouth when the PC plays it."""
        if rate != 24000:
            idx = np.linspace(0, len(pcm) - 1, int(len(pcm) * 24000 / rate)).astype(int)
            pcm = pcm[idx]
        data = pcm.astype('<i2').tobytes()
        frame = 960  # 40 ms
        levels = [int(min(255, np.sqrt(np.mean(pcm[i:i + frame].astype(np.float32) ** 2)) / 40))
                  for i in range(0, len(pcm), frame)]
        if self.out_esp:
            if self.face:
                self.face.speech(pcm, 24000, time.time() + 0.15)
            self.link.send_audio(data)
            t0 = time.time()
            dur = len(pcm) / 24000
            while time.time() - t0 < dur + 0.3:   # the ESP animates its own mouth from what it plays
                if self.stop_flag.is_set():
                    self.link.flush_audio(); return
                time.sleep(0.05)
            return
        self._ensure_pc()
        t0 = time.time() + self.args.audio_delay   # Bluetooth/PipeWire output latency
        if self.face:
            self.face.speech(pcm, 24000, t0)
        writer = threading.Thread(target=self._write_pc, args=(data,), daemon=True)
        writer.start()
        for i, lvl in enumerate(levels):
            if self.stop_flag.is_set():
                break
            wait = t0 + i * 0.04 - time.time()
            if wait > 0:
                time.sleep(wait)
            self.link.mouth(lvl)
        self.link.mouth(0)
        writer.join(timeout=2)

    def _write_pc(self, data):
        try:
            for i in range(0, len(data), 4800):
                if self.stop_flag.is_set():
                    return
                self.proc.stdin.write(data[i:i + 4800]); self.proc.stdin.flush()
        except (BrokenPipeError, OSError):
            self.proc = None

    def interrupt(self):
        self.stop_flag.set()
        if self.face:
            self.face.stop_speech()
        if self.proc:
            self.proc.kill(); self.proc = None
        self.link.flush_audio()
        self.link.mouth(0)


class Assistant:
    def __init__(self, args):
        self.args = args
        self.events = queue.Queue()
        self.link = EspLink(on_event=self.events.put)
        self.face = None if args.no_live_face else LiveFace(self.link, log)
        self.speaker = Speaker(self.link, args, self.face)
        self.mic = Mic(args.mic)
        self.state = 'idle'
        self.emotion = 'neutral'
        try:
            self.outfit = [k for k, _ in OUTFITS].index(open(OUTFIT_FILE).read().strip())
        except (OSError, ValueError):
            self.outfit = 0
        self.apply_outfit()
        self.turn_id = 0
        self.loop = asyncio.new_event_loop()
        threading.Thread(target=self.loop.run_forever, daemon=True).start()
        threading.Thread(target=self._heartbeat, daemon=True).start()
        threading.Thread(target=self._stdin, daemon=True).start()

    # ---------- plumbing ----------
    def _heartbeat(self):
        while True:
            self.link.heartbeat(); time.sleep(0.5)

    def _stdin(self):
        for line in sys.stdin:
            self.events.put('KEY ' + line.strip())

    def set_state(self, s, sub=None):
        self.state = s
        self.link.state(s)
        if self.face:
            self.face.send(state=s)
            if s != 'speaking':
                self.face.stop_speech()
        if sub is not None:
            self.link.subtitle(sub)

    def set_emotion(self, e):
        if e != self.emotion:
            self.emotion = e
            self.link.emotion(e)
            if self.face:
                self.face.send(emotion=e)

    # ---------- models ----------
    def load_models(self):
        self.set_state('thinking', 'Waking up...')
        log('loading Whisper', self.args.stt)
        from faster_whisper import WhisperModel
        self.stt = WhisperModel(self.args.stt, device='cpu', compute_type='int8', cpu_threads=6)
        log('loading Chatterbox Turbo on GPU')
        import torch
        from chatterbox.tts_turbo import ChatterboxTurboTTS
        self.torch = torch
        self.tts = ChatterboxTurboTTS.from_pretrained(device='cuda' if torch.cuda.is_available() else 'cpu')
        if self.args.voice and os.path.exists(self.args.voice):
            self.tts.prepare_conditionals(self.args.voice)
        log('warming up TTS (first GPU run compiles kernels)')
        for txt in ('Hello there.', 'Warming up my voice, one moment please.'):
            self.tts.generate(txt)
        log('connecting to Claude')
        from claude_agent_sdk import ClaudeAgentOptions, ClaudeSDKClient
        opts = ClaudeAgentOptions(
            model=self.args.model, system_prompt=PERSONA, include_partial_messages=True,
            effort=self.args.effort, thinking={'type': 'disabled'} if self.args.effort == 'low' else None,
            tools=['WebSearch', 'WebFetch'], allowed_tools=['WebSearch', 'WebFetch'],
            setting_sources=[], cwd=RUNTIME, max_turns=6)
        self.client = ClaudeSDKClient(options=opts)
        asyncio.run_coroutine_threadsafe(self.client.connect(), self.loop).result(60)
        log('ready')

    # ---------- listening ----------
    def listen(self):
        """Record until ~0.9 s of silence after speech (energy VAD with adaptive noise floor)."""
        self.set_state('listening', '')
        self.set_emotion('neutral')
        self.mic.start()
        frames, speech, silence_ms, noise = [], False, 0, None
        started = time.time()
        while True:
            try:
                ev = self.events.get_nowait()
                if ev in ('TAP',) or ev.startswith('KEY'):
                    if speech:
                        break          # second tap: done talking
                    self.mic.stop(); self.set_state('idle', ''); return None
                self.handle_side_event(ev)
            except queue.Empty:
                pass
            try:
                chunk = self.mic.q.get(timeout=0.2)
            except queue.Empty:
                continue
            rms = float(np.sqrt(np.mean(chunk.astype(np.float32) ** 2)))
            noise = rms if noise is None else (noise * 0.95 + rms * 0.05 if not speech else noise)
            self.link.mic(min(255, rms / 8))
            loud = rms > max(150.0, noise * 3.0)
            if loud:
                speech, silence_ms = True, 0
            elif speech:
                silence_ms += 32
            if speech:
                frames.append(chunk)
            elif len(frames) < 10:
                frames.append(chunk)  # keep ~0.3 s of pre-roll
            else:
                frames = frames[1:] + [chunk]
            if speech and silence_ms > self.args.silence_ms:
                break
            if not speech and time.time() - started > 8:
                self.mic.stop(); self.set_state('idle', ''); return None
            if time.time() - started > 30:
                break
        self.mic.stop()
        self.link.mic(0)
        audio = np.concatenate(frames).astype(np.float32) / 32768.0
        t = time.time()
        segs, _ = self.stt.transcribe(audio, language='en', beam_size=1, initial_prompt='Kaan, Miku.')
        text = ' '.join(s.text for s in segs).strip()
        log(f'STT {time.time() - t:.2f}s:', text)
        return text or None

    # ---------- thinking + speaking ----------
    def respond(self, user_text):
        self.turn_id += 1
        turn = self.turn_id
        self.speaker.stop_flag.clear()
        self.set_state('thinking', '')
        self.set_emotion('thinking')
        sentences = queue.Queue()
        audio_q = queue.Queue(maxsize=4)

        async def ask():
            from claude_agent_sdk.types import StreamEvent
            buf = ''
            await self.client.query(user_text)
            async for msg in self.client.receive_response():
                if turn != self.turn_id:
                    continue
                if isinstance(msg, StreamEvent):
                    ev = msg.event
                    if ev.get('type') == 'content_block_delta' and ev.get('delta', {}).get('type') == 'text_delta':
                        buf += ev['delta']['text']
                        # Emit each finished sentence as soon as the next one starts (pipelines TTS).
                        while (m := re.match(r'\s*(.+?[.!?…]+)\s+', buf, re.S)):
                            sentences.put(m.group(1).strip()); buf = buf[m.end():]
                    elif ev.get('type') == 'content_block_start' and ev.get('content_block', {}).get('type') == 'tool_use':
                        self.link.subtitle('Searching the web...')
            if buf.strip():
                sentences.put(buf.strip())
            sentences.put(None)

        fut = asyncio.run_coroutine_threadsafe(ask(), self.loop)

        def synth():
            while True:
                s = sentences.get()
                if s is None or turn != self.turn_id:
                    audio_q.put(None); return
                clean = clean_for_tts(s)
                if not clean:
                    continue
                t = time.time()
                wav = self.tts.generate(clean)
                pcm = self.voice_fx((wav.squeeze().clamp(-1, 1).cpu().numpy() * 32767).astype(np.int16))
                log(f'TTS {time.time() - t:.2f}s for {len(pcm) / self.tts.sr:.1f}s:', clean)
                audio_q.put((s, pcm))

        threading.Thread(target=synth, daemon=True).start()
        spoken = []
        while True:
            # A tap while speaking interrupts and starts listening again.
            try:
                ev = self.events.get_nowait()
                if ev == 'TAP' or ev.startswith('KEY'):
                    self.interrupt(); self.events.put('TAP'); return
                self.handle_side_event(ev)
            except queue.Empty:
                pass
            try:
                item = audio_q.get(timeout=0.1)
            except queue.Empty:
                continue
            if item is None or turn != self.turn_id:
                break
            sentence, pcm = item
            self.set_emotion(first_emotion(sentence, self.emotion if self.emotion != 'thinking' else 'neutral'))
            spoken.append(subtitle_text(sentence))
            self.set_state('speaking', ' '.join(spoken)[-160:])
            self.speaker.play(pcm, self.tts.sr)
            if self.speaker.stop_flag.is_set():
                return
        try:
            fut.result(timeout=1)
        except Exception as e:  # noqa: BLE001
            log('Claude error:', e)
            if not spoken:
                self.say_simple("Sorry Kaan, I couldn't reach my brain just now.", 'sad')
        self.set_state('idle', ' '.join(spoken)[-160:])
        self.set_emotion('neutral')

    def voice_fx(self, pcm):
        """Optional pitch shift (ffmpeg rubberband, ~90 ms per 6 s) for a younger, brighter original voice."""
        if not self.args.pitch:
            return pcm
        ratio = 2 ** (self.args.pitch / 12)
        af = (f'rubberband=pitch={ratio}:formant={"preserved" if self.args.keep_formant else "shifted"},'
              'equalizer=f=3500:t=q:w=1.2:g=3')  # a little extra brightness
        sr = str(self.tts.sr)
        out = subprocess.run(['ffmpeg', '-v', 'error', '-f', 's16le', '-ar', sr, '-ac', '1', '-i', '-', '-af', af,
                              '-f', 's16le', '-ar', sr, '-ac', '1', '-'], input=pcm.tobytes(), capture_output=True)
        return np.frombuffer(out.stdout, dtype='<i2').copy() if out.returncode == 0 and out.stdout else pcm

    def say_simple(self, text, emotion='neutral'):
        self.set_emotion(emotion)
        wav = self.tts.generate(text)
        pcm = self.voice_fx((wav.squeeze().clamp(-1, 1).cpu().numpy() * 32767).astype(np.int16))
        self.set_state('speaking', text)
        self.speaker.play(pcm, self.tts.sr)

    def interrupt(self):
        log('interrupted')
        self.turn_id += 1
        self.speaker.interrupt()
        try:
            asyncio.run_coroutine_threadsafe(self.client.interrupt(), self.loop).result(5)
        except Exception:  # noqa: BLE001
            pass

    def apply_outfit(self):
        key, label = OUTFITS[self.outfit]
        if self.face:
            self.face.send(outfit=key)
        self.link.cmd('K', label)

    def next_outfit(self):
        self.outfit = (self.outfit + 1) % len(OUTFITS)
        try:
            with open(OUTFIT_FILE, 'w') as f:
                f.write(OUTFITS[self.outfit][0])
        except OSError:
            pass
        log('outfit:', OUTFITS[self.outfit][0])
        self.apply_outfit()

    def handle_side_event(self, ev):
        if ev.startswith('CFG'):
            kv = dict(p.split('=', 1) for p in ev.split()[1:] if '=' in p)
            self.speaker.out_esp = kv.get('out') == 'esp'
            if self.face and kv.get('rot') in ('1', '3'):
                self.face.send(rot=int(kv['rot']))
            log('ESP config:', kv)
        elif ev.startswith(('READY', 'LINK')):
            log('ESP', ev)
            if ev == 'LINK up' or ev.startswith('READY'):
                self.link.state(self.state); self.link.emotion(self.emotion)
                self.apply_outfit()
        elif ev == 'OUTFIT':
            self.next_outfit()
        elif ev.startswith('KEY '):
            pass

    # ---------- main loop ----------
    def run(self):
        self.link.connected.wait(15)
        self.link.cmd('?')
        self.load_models()
        self.say_simple("[happy] Hi Kaan! I'm ready. Tap me when you want to talk.", 'happy')
        self.set_state('idle', 'Tap me to talk')
        self.set_emotion('neutral')
        while True:
            ev = self.events.get()
            if ev == 'TAP' or ev == 'KEY ':
                text = self.listen()
                if text:
                    self.respond(text)
            elif ev.startswith('KEY '):
                self.respond(ev[4:])
            else:
                self.handle_side_event(ev)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--stt', default='base.en', help='faster-whisper model (base.en fast, small.en more accurate)')
    p.add_argument('--model', default='haiku', help='Claude model alias (haiku fastest; sonnet smarter, ~same speed for short replies)')
    p.add_argument('--effort', default='low', help='low = fastest first word (~0.5 s measured), medium/high = more reasoning')
    p.add_argument('--voice', default=None, help='reference wav (5-10 s, original voice) for the TTS; default: Turbo female voice')
    p.add_argument('--pitch', type=float, default=0, help='pitch shift in semitones (e.g. 3 for a brighter, younger voice)')
    p.add_argument('--shift-formant', dest='keep_formant', action='store_false', help='also shift timbre (chipmunk-like)')
    p.add_argument('--mic', default=None, help='PipeWire source name (default source if omitted)')
    p.add_argument('--audio-delay', type=float, default=0.25, help='PC output latency for lip sync (s); ~0.25 for Bluetooth')
    p.add_argument('--silence-ms', type=int, default=900)
    p.add_argument('--no-live-face', action='store_true', help='do not run the live 3D face; the ESP plays its SD loops')
    args = p.parse_args()
    os.environ.setdefault('HSA_OVERRIDE_GFX_VERSION', '11.0.0')  # Navi 33 (gfx1102) -> gfx1100 kernels
    os.environ.setdefault('MIOPEN_FIND_MODE', 'FAST')  # without it TTS runs ~6x slower on this GPU
    Assistant(args).run()


if __name__ == '__main__':
    main()
