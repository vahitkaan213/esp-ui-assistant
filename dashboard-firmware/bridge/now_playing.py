"""Album art for the ESP NOW PLAYING page.

Order: 1) iTunes Search API (internet, only on a clear title+artist match),
2) the player's own mpris:artUrl (file:// or http(s)), 3) nothing.
Every image is converted by the system ffmpeg to raw RGB565 little-endian,
ART x ART pixels, letterboxed on the dark card colour, so the ESP only copies bytes.
Standard library only; ffmpeg is an external program (/usr/bin/ffmpeg).

Also: an accent colour picked from the cover (for the page theme) and synced
lyrics from LRCLIB (https://lrclib.net, no key), sent to the ESP as plain
ASCII "S|U|I\n" + "ms<TAB>text" lines.

Privacy: the iTunes and LRCLIB lookups send the current title and artist to
Apple and LRCLIB.
"""
import colorsys
import hashlib
import json
import logging
import os
import re
import shutil
import subprocess
import tempfile
import threading
import time
import struct
import unicodedata
from urllib.parse import quote, unquote, urlparse
from urllib.request import Request, urlopen

ART = 216
ART_BYTES = ART * ART * 2
MAX_DOWNLOAD = 4 * 1024 * 1024
USER_AGENT = 'esp-dashboard/1.0'
FFMPEG = shutil.which('ffmpeg') or '/usr/bin/ffmpeg'


def normalize(value):
    original = str(value)
    value = unicodedata.normalize('NFKD', original.lower()).encode('ascii', 'ignore').decode()
    if not re.sub(r'[^a-z0-9]+', '', value):
        # Japanese/Chinese/Korean titles fold to nothing in ASCII; compare the letters themselves
        # (an empty key used to match any song).
        return ''.join(ch for ch in unicodedata.normalize('NFKC', original).casefold() if ch.isalnum())
    value = re.sub(r'[\(\[].*?[\)\]]', ' ', value)          # (feat. ...), [Remastered]
    value = re.sub(r'\b(feat|ft)\b.*', ' ', value)
    return ' '.join(re.sub(r'[^a-z0-9]+', ' ', value).split())


def _download(url, timeout=8):
    with urlopen(Request(url, headers={'User-Agent': USER_AGENT}), timeout=timeout) as response:
        data = response.read(MAX_DOWNLOAD + 1)
    if len(data) > MAX_DOWNLOAD:
        raise ValueError('image too large')
    return data


def itunes_art(title, artist):
    """Return cover bytes from iTunes, or None when there is no clear match."""
    want_title, artists = normalize(title), [normalize(a) for a in re.split(r',|&| x |/', artist) if normalize(a)]
    if not want_title or not artists:
        return None
    url = ('https://itunes.apple.com/search?media=music&entity=song&limit=10&term='
           + quote(f'{artists[0]} {want_title}'))
    with urlopen(Request(url, headers={'User-Agent': USER_AGENT}), timeout=8) as response:
        results = json.load(response).get('results', [])
    for item in results:
        got_title, got_artist = normalize(item.get('trackName', '')), normalize(item.get('artistName', ''))
        title_ok = got_title == want_title or got_title.startswith(want_title) or want_title.startswith(got_title)
        artist_ok = any(a in got_artist or got_artist in a for a in artists)
        if title_ok and artist_ok and item.get('artworkUrl100'):
            return _download(item['artworkUrl100'].replace('100x100bb', '600x600bb'))
    return None


def player_art(art_url):
    if not art_url:
        return None
    parsed = urlparse(art_url)
    if parsed.scheme in ('http', 'https'):
        return _download(art_url)
    if parsed.scheme == 'file':
        path = unquote(parsed.path)
        # Flatpak browsers (Chrome) report paths inside their private /tmp.
        candidates = [path]
        if path.startswith('/tmp/'):
            run = f'/run/user/{os.getuid()}/.flatpak'
            if os.path.isdir(run):
                candidates += [os.path.join(run, app, path.lstrip('/')) for app in os.listdir(run)]
        for candidate in candidates:
            if os.path.isfile(candidate) and os.path.getsize(candidate) <= MAX_DOWNLOAD:
                with open(candidate, 'rb') as f:
                    return f.read()
    return None


def to_rgb565(data):
    with tempfile.TemporaryDirectory() as tmp:
        source = os.path.join(tmp, 'art')
        with open(source, 'wb') as f:
            f.write(data)
        result = subprocess.run(
            [FFMPEG, '-v', 'error', '-nostdin', '-i', source, '-frames:v', '1', '-vf',
             f'scale={ART}:{ART}:force_original_aspect_ratio=decrease:flags=lanczos,'
             f'pad={ART}:{ART}:(ow-iw)/2:(oh-ih)/2:color=0x101018',
             '-f', 'rawvideo', '-pix_fmt', 'rgb565le', 'pipe:1'],
            capture_output=True, timeout=15)
    if result.returncode or len(result.stdout) != ART_BYTES:
        raise ValueError('ffmpeg could not convert the cover')
    return result.stdout


def accent_rgb565(pixels):
    """Dominant vivid colour of an RGB565 LE image, brightened for dark UI; -1 if grey."""
    bins = [[0.0, 0.0, 0.0, 0.0] for _ in range(24)]  # weight, r, g, b per hue bin
    for i in range(0, len(pixels), 2 * 3):               # every 3rd pixel is plenty
        p = pixels[i] | pixels[i + 1] << 8
        r, g, b = (p >> 11) * 255 // 31, (p >> 5 & 63) * 255 // 63, (p & 31) * 255 // 31
        h, sat, val = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
        if sat < 0.25 or val < 0.2:
            continue
        w = sat * val
        bin_ = bins[int(h * 24) % 24]
        bin_[0] += w; bin_[1] += r * w; bin_[2] += g * w; bin_[3] += b * w
    best = max(bins, key=lambda b: b[0])
    if best[0] < 40:   # practically grey/black cover
        return -1
    h, sat, val = colorsys.rgb_to_hsv(best[1] / best[0] / 255, best[2] / best[0] / 255, best[3] / best[0] / 255)
    r, g, b = colorsys.hsv_to_rgb(h, min(max(sat, 0.45), 0.8), max(val, 0.9))
    return (int(r * 31) << 11) | (int(g * 63) << 5) | int(b * 31)


LATIN_FOLD = str.maketrans({'ı': 'i', 'İ': 'I', 'ş': 's', 'Ş': 'S', 'ğ': 'g', 'Ğ': 'G',
                            'ł': 'l', 'Ł': 'L', '’': "'", '‘': "'", '“': '"', '”': '"'})


def _wide(text):
    return text and all(unicodedata.east_asian_width(ch) in ('W', 'F') for ch in text)


def lyric_text(value):
    """One lyric line for the ESP: Latin is folded to ASCII (its built-in font), while
    Japanese/Chinese/Korean characters stay as UTF-8 and are drawn from the glyph pack
    appended to the lyrics (Kaan 2026-11-19: Japanese songs showed only '. . .')."""
    out = []
    for ch in str(value).translate(LATIN_FOLD):
        folded = unicodedata.normalize('NFKD', ch).encode('ascii', 'ignore').decode()
        if folded:
            out.append(folded)
        elif ch.isspace():
            out.append(' ')
        else:
            wide = unicodedata.normalize('NFKC', ch)   # halfwidth katakana -> fullwidth
            if _wide(wide):
                out.append(wide)
    return ' '.join(''.join(out).split())[:120]


# Glyph pack for non-ASCII lyric characters, appended to the lyrics after a NUL byte:
#   'GLY1' u16 count u8 cell_height u8 0, then count x 16-byte entries sorted by code point
#   (u32 cp, i8 x, u8 w, u8 y0, u8 h, u8 advance, 3 pad, u32 offset), then 4-bit alpha
#   bitmaps (w*h, row-major, high nibble first, each padded to a byte).
# Rows share the ESP Latin font's 64-row cell with the baseline on row 50.
CJK_FONT = '/usr/share/fonts/noto-cjk/NotoSansCJK-Black.ttc'
GLYPH_SIZE, GLYPH_CELL, GLYPH_ROWS, GLYPH_BASE, GLYPH_ADVANCE = 42, 48, 64, 50, 44
GLYPH_MAX = 1500


def glyph_pack(text):
    chars = sorted({ch for ch in text if ord(ch) > 127})[:GLYPH_MAX]
    if not chars or not os.path.exists(CJK_FONT) or not shutil.which('ffmpeg'):
        return b''
    cols = 32
    rows = (len(chars) + cols - 1) // cols
    width = cols * GLYPH_CELL
    filters = [f"drawtext=fontfile='{CJK_FONT}':text='{ch}':expansion=none:fontsize={GLYPH_SIZE}:fontcolor=white:"
               f"x={(i % cols) * GLYPH_CELL}+({GLYPH_CELL}-tw)/2:y={(i // cols) * GLYPH_ROWS + GLYPH_BASE}-max_glyph_a"
               for i, ch in enumerate(chars)]
    with tempfile.NamedTemporaryFile('w', suffix='.txt', encoding='utf-8') as graph:
        graph.write(f'color=c=black:s={width}x{rows * GLYPH_ROWS}:d=1,format=gray,' + ','.join(filters))
        graph.flush()
        done = subprocess.run(['ffmpeg', '-v', 'error', '-filter_complex_script', graph.name, '-frames:v', '1',
                               '-f', 'rawvideo', '-pix_fmt', 'gray', '-'], capture_output=True, timeout=30)
    pixels = done.stdout
    if done.returncode or len(pixels) != width * rows * GLYPH_ROWS:
        logging.debug('glyph pack: ffmpeg failed: %s', done.stderr[-300:])
        return b''
    entries, data = [], bytearray()
    for i, ch in enumerate(chars):
        cx, cy = (i % cols) * GLYPH_CELL, (i // cols) * GLYPH_ROWS
        cell = [pixels[(cy + y) * width + cx:(cy + y) * width + cx + GLYPH_CELL] for y in range(GLYPH_ROWS)]
        ys = [y for y in range(GLYPH_ROWS) if max(cell[y]) > 8]
        xs = [x for x in range(GLYPH_CELL) if any(cell[y][x] > 8 for y in ys)]
        if not ys:
            entries.append(struct.pack('<IbBBBB3xI', ord(ch), 0, 0, 0, 0, GLYPH_ADVANCE, len(data)))
            continue
        x0, x1, y0, y1 = xs[0], xs[-1], ys[0], ys[-1]
        nibbles = [cell[y][x] >> 4 for y in range(y0, y1 + 1) for x in range(x0, x1 + 1)]
        nibbles += [0] * (len(nibbles) % 2)
        entries.append(struct.pack('<IbBBBB3xI', ord(ch), x0 - (GLYPH_CELL - GLYPH_ADVANCE) // 2, x1 - x0 + 1,
                                   y0, y1 - y0 + 1, GLYPH_ADVANCE, len(data)))
        data += bytes(nibbles[k] << 4 | nibbles[k + 1] for k in range(0, len(nibbles), 2))
    return b'GLY1' + struct.pack('<HBB', len(entries), GLYPH_ROWS, 0) + b''.join(entries) + bytes(data)


def lyrics_payload(text, title=''):
    """Lyrics text as UTF-8, plus the glyph pack after a NUL when non-ASCII characters occur.
    The pack also covers the title (Lyric Art shows it as the intro). With no lyrics but a
    Japanese title the payload is 'N' (none) + the pack, so the title can still be drawn."""
    art_title = lyric_text(title)
    if not text and art_title.isascii():
        return b''
    body = (text or 'N\n').encode()
    pack = glyph_pack(text + art_title) if not (text + art_title).isascii() else b''
    return body + b'\0' + pack if pack else body


def _lrclib(path, params):
    query = '&'.join(f'{k}={quote(str(v))}' for k, v in params.items() if v)
    try:
        with urlopen(Request(f'https://lrclib.net/api/{path}?{query}', headers={'User-Agent': USER_AGENT}),
                     timeout=8) as response:
            return json.load(response)
    except Exception as error:   # 404 = not found
        logging.debug('lrclib %s: %s', path, error)
        return None


def _title_key(value):
    """Letters and digits of any script, case-folded (keeps both parts of mixed titles)."""
    return ''.join(ch for ch in unicodedata.normalize('NFKC', str(value)).casefold() if ch.isalnum())


def _title_matches(title, track_name):
    """Same song: equal normalized titles, or one title contains the other
    ('ブレインロット' / 'ブレインロット - Brain Rot')."""
    if normalize(title) and normalize(title) == normalize(track_name):
        return True
    want, got = _title_key(title), _title_key(track_name)
    return min(len(want), len(got)) >= 3 and (want in got or got in want)


def latin_alias(track_name):
    """The Latin part of a mixed title ('ブレインロット - Brain Rot' -> 'Brain Rot'), else ''."""
    folded = ' '.join(re.sub(r'[^A-Za-z0-9\'!?&.]+', ' ', unicodedata.normalize('NFKD', str(track_name))
                             .encode('ascii', 'ignore').decode()).split())
    return folded if len(folded) >= 2 else ''


def lyrics_lookup(title, artist, length_ms):
    """(lyrics text or '', Latin alias of a Japanese-only title or '').

    Japanese-only titles (Kaan 2026-11-19): LRCLIB often lists them with an extra Latin part
    ('ブレインロット - Brain Rot') or with the artist in kanji ('東京真中' for 'Tokyo Manaka'),
    so titles may contain one another and a title-only search is tried as well. The track
    length must still agree within 3 s, otherwise synced lines would be off."""
    artist = re.split(r',|&| x |/', artist)[0].strip()
    if not title:
        return '', ''
    seconds = round(length_ms / 1000) if length_ms else 0
    found = _lrclib('get', {'artist_name': artist, 'track_name': title, 'duration': seconds}) if artist else None
    alias = ''
    if not found:
        searches = [{'artist_name': artist, 'track_name': title}] if artist else []
        searches.append({'track_name': title})
        for params in searches:
            for item in _lrclib('search', params) or []:
                if not _title_matches(title, item.get('trackName', '')):
                    continue
                alias = alias or latin_alias(item.get('trackName', ''))
                if seconds and abs((item.get('duration') or 0) - seconds) > 3:
                    continue
                if not found or (item.get('syncedLyrics') and not found.get('syncedLyrics')):
                    found = item
            if found and found.get('syncedLyrics'):
                break
    if found:
        alias = alias or latin_alias(found.get('trackName', ''))
    if not found:
        return '', alias
    if found.get('instrumental'):
        return 'I\n', alias
    lines = []
    if found.get('syncedLyrics'):
        for line in found['syncedLyrics'].splitlines():
            m = re.match(r'\[(\d+):(\d+(?:\.\d+)?)\](.*)', line)
            if m:
                ms = int((int(m.group(1)) * 60 + float(m.group(2))) * 1000)
                lines.append(f'{ms}\t{lyric_text(m.group(3))}')
        return ('S\n' + '\n'.join(lines[:300]) + '\n' if lines else ''), alias
    plain = [lyric_text(line) for line in (found.get('plainLyrics') or '').splitlines()]
    return ('U\n' + '\n'.join(f'0\t{line}' for line in plain[:300]) + '\n' if plain else ''), alias


def lyrics_text(title, artist, length_ms):
    """Return the ESP lyrics text, or '' when LRCLIB has nothing that matches."""
    return lyrics_lookup(title, artist, length_ms)[0]


class ArtWorker(threading.Thread):
    """Resolves art for store.media in the background; never blocks polling."""

    def __init__(self, store):
        super().__init__(daemon=True)
        self.store = store
        self.cache = {}   # key -> (art id, pixels or None, origin, accent, lyrics id, lyrics bytes, latin title alias)
        self.order = []

    @staticmethod
    def key_of(media):
        if not media.get('title'):
            return None
        return (media['service'], media['title'], media['artist'], media.get('art_url', ''))

    def resolve(self, media):
        for origin, fetch in (('itunes', lambda: itunes_art(media['title'], media['artist'])),
                              ('player', lambda: player_art(media.get('art_url', '')))):
            try:
                data = fetch()
                if data:
                    return to_rgb565(data), origin
            except Exception as error:  # network/ffmpeg trouble: try the next source
                logging.debug('art %s: %s', origin, error)
        return None, 'none'

    def lookup(self, key):
        """The resolved cache tuple for a key, else None."""
        return self.cache.get(key)

    def run(self):
        while True:
            with self.store.lock:
                media = dict(self.store.media)
                length_ms = self.store.media_clock.get('length_ms', 0)
            key = self.key_of(media)
            if key and key not in self.cache:
                pixels, origin = self.resolve(media)
                art_id = hashlib.sha1(pixels).hexdigest()[:12] if pixels else ''
                accent = accent_rgb565(pixels) if pixels else -1
                try:
                    text, alias = lyrics_lookup(media['title'], media['artist'], length_ms)
                    lyrics = lyrics_payload(text, media['title'])
                except Exception as error:
                    logging.debug('lyrics: %s', error)
                    lyrics, alias = b'', ''
                lyrics_id = hashlib.sha1(lyrics).hexdigest()[:12] if lyrics else ''
                self.cache[key] = (art_id, pixels, origin, accent, lyrics_id, lyrics, alias)
                self.order.append(key)
                while len(self.order) > 16:
                    self.cache.pop(self.order.pop(0), None)
                logging.info('art for %r: %s, accent %d, lyrics %s', media['title'], origin, accent,
                             lyrics[:1].decode() or 'none')
                with self.store.lock:
                    self.store.data['rev'] += 1   # tell the ESP a new art id exists
            time.sleep(0.4)
