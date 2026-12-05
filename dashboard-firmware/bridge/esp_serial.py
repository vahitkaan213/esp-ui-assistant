"""Send a wallpaper JPEG to the ESP UI over its USB CDC serial port.

Standard library only (the bridge runs on the system Python). The port is
matched by USB product name, so other Espressif boards on the PC (the
Xiaozhi USB microphone exposes no serial port at all) are never opened.
"""
import glob
import os
import re
import select
import termios
import threading
import time
import zlib

PORT_GLOB = '/dev/serial/by-id/usb-Espressif_Systems_ESP_UI_Touch_Keyboard_*-if01'
CHUNK = 2048  # must match the firmware's acknowledgement size
MAX_BYTES = 1024 * 1024
NAME_RE = re.compile(r'^[A-Za-z0-9_-]{1,32}\.jpg$')
_lock = threading.Lock()


class UploadError(RuntimeError):
    pass


def find_port():
    ports = sorted(glob.glob(PORT_GLOB))
    if len(ports) != 1:
        raise UploadError('ESP UI USB bağlantısı bulunamadı.' if not ports else 'Birden fazla ESP UI bulundu.')
    return ports[0]


class _Link:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        attrs = termios.tcgetattr(self.fd)
        attrs[0] = attrs[1] = attrs[3] = 0
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        # 115200, never 1200: 1200 baud asks the board to enter its bootloader.
        attrs[4] = attrs[5] = termios.B115200
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        termios.tcflush(self.fd, termios.TCIFLUSH)
        self.buffer = b''

    def write(self, data):
        view = memoryview(data)
        while view:
            select.select([], [self.fd], [], 2)
            sent = os.write(self.fd, view)
            view = view[sent:]

    def expect(self, prefix, timeout, exact=False):
        """Return the first matching UPLOAD line; ignore other firmware log lines."""
        until = time.monotonic() + timeout
        while True:
            while b'\n' in self.buffer:
                line, self.buffer = self.buffer.split(b'\n', 1)
                text = line.decode(errors='replace').strip()
                if text.startswith('UPLOAD ERR'):
                    raise UploadError('ESP reddetti: ' + text[11:])
                if text == prefix or (not exact and text.startswith(prefix)):
                    return text
            left = until - time.monotonic()
            if left <= 0:
                raise UploadError('ESP yanıt vermedi.')
            if select.select([self.fd], [], [], left)[0]:
                self.buffer += os.read(self.fd, 4096)

    def close(self):
        os.close(self.fd)


def send_wallpaper(name, data, port=None):
    """Upload `data` as /wallpapers/<name>; return (index, total, load_ms).

    If the card already has the same picture, nothing is added: the existing one is
    selected and the third value is its file name (str) instead of load_ms (int)."""
    if not NAME_RE.match(name):
        raise UploadError('Dosya adı geçersiz.')
    if not 64 <= len(data) <= MAX_BYTES or data[:3] != b'\xff\xd8\xff':
        raise UploadError('Geçerli bir JPEG değil veya 1 MB sınırını aşıyor.')
    if b'\xff\xc2' in data[:data.find(b'\xff\xda') if b'\xff\xda' in data else len(data)]:
        raise UploadError('Progressive JPEG desteklenmiyor.')
    with _lock:
        link = _Link(port or find_port())
        try:
            link.write(b'P%s %d %08x\n' % (name.encode(), len(data), zlib.crc32(data)))
            link.expect('UPLOAD READY', 5)
            for start in range(0, len(data), CHUNK):
                chunk = data[start:start + CHUNK]
                link.write(chunk)
                link.expect('UPLOAD ACK %d' % (start + len(chunk)), 5, exact=True)
            # 'UPLOAD DONE idx total ms' or 'UPLOAD DUP idx total existing-name'. The first
            # upload after boot may hash every card picture once (~0.2 s each), hence 60 s.
            done = link.expect('UPLOAD D', 60).split()
            if done[1] == 'DUP':
                return int(done[2]), int(done[3]), done[4]
            return int(done[2]), int(done[3]), int(done[4])
        finally:
            link.close()


def delete_wallpaper(name, port=None):
    """Delete /wallpapers/<name> on the ESP; return remaining SD wallpaper count."""
    if not NAME_RE.match(name):
        raise UploadError('Dosya adı geçersiz.')
    with _lock:
        link = _Link(port or find_port())
        try:
            link.write(b'X%s\n' % name.encode())
            line = link.expect('DELETE ', 5)
            if not line.startswith('DELETE DONE'):
                raise UploadError('ESP silemedi: ' + line[7:])
            return int(line.split()[2])
        finally:
            link.close()


PAGES = ('clock', 'slideshow', 'dashboard', 'tasks', 'cal', 'cook', 'nowplaying', 'lyricart', 'claude', 'git',
         'deck', 'info', 'brightness', 'sound', 'battery', 'wallpaper', 'keyboard')


def page(name=None, port=None):
    """Open page `name` on the ESP (or only ask when None); return the page now shown."""
    if name is not None and name not in PAGES:
        raise UploadError('Bilinmeyen sayfa.')
    with _lock:
        link = _Link(port or find_port())
        try:
            link.write(b'g%s\n' % (name or '?').encode())
            shown = link.expect('PAGE ', 5)[5:]
            if shown not in PAGES:
                raise UploadError('ESP sayfayı açamadı.')
            return shown
        finally:
            link.close()
