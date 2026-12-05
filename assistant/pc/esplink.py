"""USB CDC link to the ESP UI assistant firmware (line protocol + binary payloads).

Only the ESP UI board is ever opened (matched by its USB product name and serial number);
the Xiaozhi USB microphone exposes no serial port and is never touched.
"""
import glob
import queue
import threading
import time
import zlib

import serial

PORT_GLOB = '/dev/serial/by-id/usb-Espressif_Systems_ESP_UI_Touch_Keyboard_XXXXXXXXXXXX-if0*'


def find_port():
    ports = sorted(glob.glob(PORT_GLOB))
    return ports[0] if ports else None


class EspLink:
    def __init__(self, on_event=None):
        self.on_event = on_event or (lambda line: None)
        self.ser = None
        self.lock = threading.Lock()          # one writer at a time (binary payloads!)
        self.replies = queue.Queue()          # replies awaited by request/response helpers
        self.raw_waiter = None                # (nbytes, queue) for screenshots
        self.audio_free = 6 * 24000 * 2
        self.connected = threading.Event()
        self.jok = threading.Semaphore(2)     # live JPEG frames in flight (released by 'JOK' / 'JERR')
        self.alive = threading.Event()        # firmware answered since the port (re)opened: safe to stream binary
        threading.Thread(target=self._run, daemon=True).start()

    # ---------- connection ----------
    def _run(self):
        while True:
            port = find_port()
            if not port:
                time.sleep(1); continue
            try:
                self.ser = serial.Serial(port, 115200, timeout=0.2, write_timeout=2)
                self.alive.clear()
                threading.Thread(target=self._probe, daemon=True).start()
                self.connected.set()
                self.on_event('LINK up')
                self._reader()
            except (serial.SerialException, OSError):
                pass
            self.connected.clear()
            self.ser = None
            self.on_event('LINK down')
            time.sleep(1)

    def _probe(self):
        """Opening the port can reboot the ESP; ask until it answers before any binary payload goes out."""
        for _ in range(40):
            if self.alive.is_set() or not self.ser:
                return
            with self.lock:
                self._write(b'\n?\n')
            time.sleep(0.4)

    def _reader(self):
        buf = b''
        while True:
            if self.raw_waiter:
                n, q = self.raw_waiter
                while len(buf) < n:
                    buf += self.ser.read(65536)
                q.put(buf[:n]); buf = buf[n:]; self.raw_waiter = None
            chunk = self.ser.read(max(1, min(65536, self.ser.in_waiting)))   # return as soon as bytes arrive
            if chunk:
                buf += chunk
            while b'\n' in buf and not self.raw_waiter:
                line, buf = buf.split(b'\n', 1)
                text = line.decode(errors='replace').strip()
                if not text:
                    continue
                if text.startswith(('READY', 'CFG', 'STATUS', 'JOK', 'AOK')):
                    self.alive.set()
                if text.startswith('AOK '):
                    self.audio_free = int(text[4:]); self.replies.put(text)
                elif text.startswith(('JOK', 'JERR')):
                    self.jok.release()
                elif text.startswith(('FREADY', 'FACK', 'FDONE', 'FERR', 'STATUS', 'SPRITES')):
                    self.replies.put(text)
                elif text.startswith('FRAME '):
                    n = int(text.split()[1])
                    q = queue.Queue(); self.raw_waiter = (n, q); self.replies.put(('FRAME', q))
                else:
                    self.on_event(text)

    def _write(self, data):
        if not self.ser:
            return False
        try:
            self.ser.write(data); return True
        except (serial.SerialException, OSError):
            return False

    def _drain_replies(self):
        while not self.replies.empty():
            self.replies.get_nowait()

    def _expect(self, prefix, timeout=5):
        until = time.time() + timeout
        while time.time() < until:
            try:
                r = self.replies.get(timeout=max(0.01, until - time.time()))
            except queue.Empty:
                break
            if isinstance(r, str) and r.startswith(prefix):
                return r
            if isinstance(r, tuple) and r[0] == prefix:
                return r
            if isinstance(r, str) and r.startswith('FERR'):
                raise RuntimeError(r)
        raise TimeoutError(prefix)

    # ---------- commands ----------
    def cmd(self, letter, arg=''):
        line = (letter + (' ' + str(arg) if arg != '' else '')).replace('\n', ' ')
        with self.lock:
            return self._write(line.encode('utf-8', 'replace')[:500] + b'\n')

    def heartbeat(self): self.cmd('H')
    def state(self, s): self.cmd('S', s)
    def emotion(self, e): self.cmd('E', e)
    def mouth(self, level): self.cmd('M', int(max(0, min(255, level))))
    def mic(self, level): self.cmd('L', int(max(0, min(255, level))))
    def subtitle(self, text): self.cmd('T', ''.join(ch if 32 <= ord(ch) < 127 else ' ' for ch in text))

    def send_audio(self, pcm: bytes):
        """Queue 24 kHz s16le mono PCM on the ESP speaker, pacing by the ESP's free space."""
        for i in range(0, len(pcm), 8192):
            part = pcm[i:i + 8192]
            while self.audio_free < len(part) + 4096:
                time.sleep(0.02)
                with self.lock:
                    self._write(b'A 0\n')  # ask for a fresh AOK
                time.sleep(0.03)
            with self.lock:
                self._write(b'A %d\n' % len(part) + part)
            self.audio_free -= len(part)

    def flush_audio(self): self.cmd('X')

    def send_frame(self, jpeg: bytes, timeout=0.5):
        """One live 480x272 JPEG frame. At most two in flight (one decoding, one in the USB buffer), so frames
        never pile up and the picture stays current."""
        if not self.alive.is_set():
            return False
        if not self.jok.acquire(timeout=timeout):
            self.jok = threading.Semaphore(2)   # an ack got lost (ESP reset?): re-probe before streaming again
            self.alive.clear()
            threading.Thread(target=self._probe, daemon=True).start()
            return False
        with self.lock:
            # leading newline: if the ESP rebooted mid-frame, the binary tail is a 'dirty' line that would swallow
            # the next header; the newline ends it, so every frame resynchronises on its own
            if not self._write(b'\nJ %d\n' % len(jpeg) + jpeg):
                self.jok.release(); return False
        return True

    def upload(self, name, data: bytes):
        with self.lock:
            self._drain_replies()
            self._write(b'F %s %d\n' % (name.encode(), len(data)))
            self._expect('FREADY')
            for i in range(0, len(data), 16384):   # firmware acknowledges every 16 KB
                self._write(data[i:i + 16384])
                self._expect('FACK', 10)
            done = self._expect('FDONE', 10)
        if int(done.split()[1], 16) != zlib.crc32(data):
            raise RuntimeError('CRC mismatch for ' + name)

    def screenshot(self):
        with self.lock:
            self._drain_replies()
            self._write(b'D\n')
            _, q = self._expect('FRAME')
        return q.get(timeout=10)
