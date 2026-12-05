#!/usr/bin/env python3
"""Local ESP dashboard hub: stdlib HTTP, persistent tasks, KDE Connect and MPRIS."""
import argparse
import copy
import hashlib
import hmac
import json
import logging
import math
import os
from pathlib import Path
import secrets
import socket
import socketserver
import subprocess
import threading
import time
import unicodedata
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from html.parser import HTMLParser
from urllib.request import urlopen

import activity
import claude_usage
import dev_feeds
import esp_serial
import esp_wifi
import hid_inject
import now_playing
import system_stats

ROOT = Path(__file__).resolve().parent
BASE = '/modules/kdeconnect/devices/'
KDE = 'org.kde.kdeconnect'


class NotificationText(HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.parts = []

    def handle_data(self, data):
        self.parts.append(data)

    def handle_starttag(self, tag, attrs):
        if tag in ('br', 'p', 'div'):
            self.parts.append(' ')


def plain_notification(value):
    parser = NotificationText()
    parser.feed(str(value))
    return ' '.join(''.join(parser.parts).split())


def display_text(value):
    value = str(value).translate(str.maketrans({'ı': 'i', 'İ': 'I', 'ş': 's', 'Ş': 'S', 'ğ': 'g', 'Ğ': 'G'}))
    return unicodedata.normalize('NFKD', value).encode('ascii', 'ignore').decode()[:240]


def bus(*args):
    result = subprocess.run(['busctl', '--user', '--json=short', *args], capture_output=True, text=True, timeout=2)
    if result.returncode:
        raise RuntimeError('D-Bus request failed')
    return json.loads(result.stdout) if result.stdout.strip() else {}


def call(service, path, interface, method, *args):
    return bus('call', service, path, interface, method, *args).get('data', [None])[0]


def properties(service, path, interface):
    data = call(service, path, 'org.freedesktop.DBus.Properties', 'GetAll', 's', interface)
    return {key: val['data'] for key, val in data.items()}


class Store:
    def __init__(self, path):
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.lock = threading.RLock()
        self.data = {'rev': 1, 'seq': 0, 'tasks': [], 'notifications': [], 'dedup': [],
                     'pomo': {'version': 1, 'remaining': 1500, 'running': False, 'mode': 'focus',
                              'focus': 25, 'rest': 5, 'ends_at': 0}, 'seen_sources': {}}
        if self.path.exists():
            self.data.update(json.loads(self.path.read_text()))
        # Keep only the latest revision of each source notification and remove
        # KDE's rich-text tags from previously saved notification bodies.
        cleaned, sources = [], set()
        for item in self.data['notifications']:
            if item['source'] in sources:
                continue
            sources.add(item['source'])
            cleaned.append(dict(item, title=plain_notification(item['title']), text=plain_notification(item['text'])))
        if cleaned != self.data['notifications']:
            self.data['notifications'] = cleaned
            self.save()
        self.phone = {'name': '', 'connected': False}
        self.media = {'title': '', 'artist': '', 'playing': False, 'service': '', 'source': ''}
        self.last_device = 0
        self.hid_seen = []
        self.esp_host = ''  # v2.7: address of the ESP's own /api/state polls (Wi-Fi commands)
        self.weather = {'location': 'WAW', 'temperature': 0, 'code': 0, 'day': True, 'updated': 0}
        self.system = None  # system_stats.SystemMonitor, set by main()
        self.art = None     # now_playing.ArtWorker, set by main()
        self.claude = None    # claude_usage.ClaudeMonitor (v2.1), set by main()
        self.settings = None  # activity.Settings (v2.1 night mode / smart pages)
        self.pager = None     # activity.AutoPager
        self.github = None    # dev_feeds.GitHubFeed (v2.4 git page)
        self.calendar = None  # dev_feeds.CalendarFeed (v2.4 cal page)
        # Playback position changes every poll; kept outside `media` so it does
        # not bump the revision (which would redraw the dashboard constantly).
        self.media_clock = {'position_ms': 0, 'length_ms': 0, 'at': 0.0}

    def save(self):
        self.data['rev'] += 1
        temp = self.path.with_suffix('.tmp')
        temp.write_text(json.dumps(self.data, ensure_ascii=False))
        temp.chmod(0o600)
        temp.replace(self.path)

    def snapshot(self):
        with self.lock:
            p = self.data['pomo']
            if p['running'] and p['ends_at'] <= time.time():
                p['mode'] = 'rest' if p['mode'] == 'focus' else 'focus'
                p['remaining'] = p[p['mode']] * 60
                p['running'] = False
                p['ends_at'] = 0
                p['version'] += 1
                self.save()
            result = copy.deepcopy(self.data)
            result.pop('dedup', None)
            result.pop('seen_sources', None)
            result['tasks'] = [dict(task, label=display_text(task['title']), pri=task.get('pri', 0)) for task in result['tasks']]
            for item in result['notifications']:
                item['app_label'] = display_text(item['app'])
                item['title_label'] = display_text(item['title'])
                item['text_label'] = display_text(item['text'])
            result['phone'] = dict(self.phone)
            result['weather'] = dict(self.weather, valid=0 <= time.time() - self.weather['updated'] < 1800)
            result['media'] = dict(self.media, title_label=display_text(self.media['title']),
                                   artist_label=display_text(self.media['artist']),
                                   player_label=display_text(self.media.get('player', '')).upper()[:40])
            clock = self.media_clock
            position = clock['position_ms']
            if self.media['playing'] and clock['at']:
                position += int((time.time() - clock['at']) * 1000)
            if clock['length_ms']:
                position = min(position, clock['length_ms'])
            result['media']['position_ms'] = max(0, position)
            result['media']['length_ms'] = clock['length_ms']
            resolved = self.art.lookup(now_playing.ArtWorker.key_of(self.media)) if self.art else None
            result['media']['art'] = resolved[0] if resolved else ''
            result['media']['accent'] = resolved[3] if resolved else -1
            result['media']['lyrics'] = resolved[4] if resolved else ''
            # Japanese-only titles fold to nothing in ASCII: the ASCII pages get the Latin alias
            # from LRCLIB ('Brain Rot') when known, Lyric Art gets the UTF-8 title (title_art).
            if not result['media']['title_label'].strip() and self.media['title']:
                result['media']['title_label'] = (resolved[6] if resolved and len(resolved) > 6 else '') or '...'
            result['media']['title_art'] = now_playing.lyric_text(self.media['title'])
            p = result['pomo']
            if p['running']:
                p['remaining'] = max(0, math.ceil(p['ends_at'] - time.time()))
            result['device_connected'] = time.time() - self.last_device < 6
            result['system'] = self.system.snapshot() if self.system else {'valid': False}
            # v2.1 fields; older firmware ignores them.
            result['claude'] = self.claude.snapshot() if self.claude else {'valid': False}
            if self.settings:
                result['night'] = self.settings.get()['night']
            result['auto'] = self.pager.snapshot() if self.pager else {'enabled': False}
            # v2.4 developer pages; older firmware ignores the field.
            result['dev'] = {'gh': self.github.snapshot() if self.github else {'configured': False},
                             'cal': self.calendar.snapshot() if self.calendar else {'configured': False}}
            return result

    def notify(self, source, app, title, text):
        title, text = plain_notification(title), plain_notification(text)
        digest = hashlib.sha256(json.dumps([app, title, text]).encode()).hexdigest()
        with self.lock:
            if self.data['seen_sources'].get(source) == digest:
                return False
            self.data['seen_sources'][source] = digest
            self.data['seen_sources'] = dict(list(self.data['seen_sources'].items())[-256:])
            self.data['seq'] += 1
            self.data['notifications'] = [n for n in self.data['notifications'] if n['source'] != source]
            self.data['notifications'].insert(0, {
                'id': secrets.token_hex(8), 'seq': self.data['seq'], 'source': source,
                'app': str(app)[:80], 'title': str(title)[:160], 'text': str(text)[:480], 'created': time.time()})
            self.data['notifications'] = self.data['notifications'][:16]
            self.save()
            return True

    def action(self, command):
        with self.lock:
            event_id = str(command.get('event_id', ''))[:100]
            if event_id and event_id in self.data['dedup']:
                return
            kind = command.get('type')
            if kind == 'task_add':
                title = str(command.get('title', '')).strip()[:160]
                if not title or len(self.data['tasks']) >= 20:
                    raise ValueError('Görev boş olamaz; en fazla 20 görev eklenebilir.')
                task = {'id': secrets.token_hex(8), 'title': title, 'done': bool(command.get('done', False))}
                if 'pri' in command:  # v2.3 board: quadrant 3 imp+urg, 2 imp, 1 urg, 0 neither
                    task['pri'] = max(0, min(3, int(command['pri'])))
                self.data['tasks'].append(task)
            elif kind in ('task_toggle', 'task_delete', 'task_priority'):
                task = next((t for t in self.data['tasks'] if t['id'] == command.get('id')), None)
                if not task:
                    raise ValueError('Görev bulunamadı.')
                if kind == 'task_delete':
                    self.data['tasks'].remove(task)
                elif kind == 'task_priority':
                    task['pri'] = max(0, min(3, int(command.get('pri', 0))))
                else:
                    task['done'] = bool(command['done']) if 'done' in command else not task['done']
            elif kind == 'notification_dismiss':
                self.data['notifications'] = [n for n in self.data['notifications'] if n['id'] != command.get('id')]
            elif kind == 'pomo_set':
                old = self.data['pomo']
                remaining = max(0, min(7200, int(command.get('remaining', 1500))))
                focus = max(1, min(120, int(command.get('focus', old['focus']))))
                rest = max(1, min(60, int(command.get('rest', old['rest']))))
                running = bool(command.get('running')) and remaining > 0
                self.data['pomo'] = {'version': old['version'] + 1, 'remaining': remaining,
                    'running': running, 'mode': 'rest' if command.get('mode') == 'rest' else 'focus',
                    'focus': focus, 'rest': rest, 'ends_at': time.time() + remaining if running else 0}
            else:
                raise ValueError('Bilinmeyen komut.')
            if event_id:
                self.data['dedup'] = (self.data['dedup'] + [event_id])[-128:]
            self.save()


class Integrations(threading.Thread):
    def __init__(self, store):
        super().__init__(daemon=True)
        self.store = store

    def poll(self):
        devices = call(KDE, '/modules/kdeconnect', KDE + '.daemon', 'devices') or []
        connected = []
        for device in devices:
            path = BASE + device
            props = properties(KDE, path, KDE + '.device')
            if not props.get('isPaired') or not props.get('isReachable'):
                continue
            connected.append(props.get('name', 'Phone'))
            ids = call(KDE, path + '/notifications', KDE + '.device.notifications', 'activeNotifications') or []
            for ident in ids[:24]:
                try:
                    n = properties(KDE, path + '/notifications/' + ident, KDE + '.device.notifications.notification')
                    self.store.notify(device + ':' + ident, n.get('appName', 'Phone'),
                                      n.get('title', n.get('appName', '')), n.get('text') or n.get('ticker', ''))
                except (RuntimeError, subprocess.TimeoutExpired):
                    continue
        self.store.phone = {'name': ', '.join(connected), 'connected': bool(connected)}
        media = {'title': '', 'artist': '', 'playing': False, 'service': '', 'source': '', 'art_url': '', 'player': ''}
        clock = {'position_ms': 0, 'length_ms': 0, 'at': 0.0}
        names = [v['name'] for v in bus('list') if v['name'].startswith('org.mpris.MediaPlayer2.')]
        for name in names:
            try:
                props = properties(name, '/org/mpris/MediaPlayer2', 'org.mpris.MediaPlayer2.Player')
                metadata = props.get('Metadata', {})
                title = metadata.get('xesam:title', {}).get('data', '')
                artist = metadata.get('xesam:artist', {}).get('data', [])
                current = {'title': title, 'artist': ', '.join(artist), 'playing': props.get('PlaybackStatus') == 'Playing',
                           'service': name, 'source': 'Linux',
                           'art_url': metadata.get('mpris:artUrl', {}).get('data', ''), 'player': ''}
                if title:
                    try:
                        current['player'] = properties(name, '/org/mpris/MediaPlayer2', 'org.mpris.MediaPlayer2').get('Identity', '')
                    except (RuntimeError, subprocess.TimeoutExpired):
                        pass
                    media = current
                    clock = {'position_ms': int(props.get('Position', 0) or 0) // 1000,
                             'length_ms': int(metadata.get('mpris:length', {}).get('data', 0) or 0) // 1000,
                             'at': time.time()}
                    if media['playing']:
                        break
            except (RuntimeError, subprocess.TimeoutExpired):
                continue
        self.store.media_clock = clock
        if media != self.store.media:
            with self.store.lock:
                self.store.media = media
                self.store.data['rev'] += 1

    def run(self):
        while True:
            try:
                self.poll()
            except Exception as error:
                self.store.phone = {'name': '', 'connected': False}
                logging.debug('Integration poll: %s', type(error).__name__)
            time.sleep(0.8)


class DesktopNotifications(threading.Thread):
    """Passively observe Linux Notify calls without replacing Plasma's daemon."""
    def __init__(self, store):
        super().__init__(daemon=True)
        self.store = store

    def run(self):
        while True:
            process = None
            try:
                kde_owner = call('org.freedesktop.DBus', '/org/freedesktop/DBus',
                                 'org.freedesktop.DBus', 'GetNameOwner', 's', KDE)
                process = subprocess.Popen(['busctl', '--user', '--json=short', 'monitor',
                    'org.freedesktop.Notifications'], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
                pending = {}
                for line in process.stdout:
                    try:
                        event = json.loads(line)
                        values = event.get('payload', {}).get('data', [])
                        if event.get('member') == 'Notify' and len(values) >= 5:
                            sender = event.get('sender', '')
                            hints = values[6] if len(values) > 6 else {}
                            desktop = str(hints.get('desktop-entry', {}).get('data', '')).lower()
                            if sender == kde_owner or 'kdeconnect' in desktop or values[0].lower() in ('kde connect', 'kdeconnect'):
                                continue
                            pending[(sender, event['cookie'])] = (values[0], values[3], values[4])
                            pending = dict(list(pending.items())[-128:])
                        elif 'reply_cookie' in event:
                            item = pending.pop((event.get('destination'), event['reply_cookie']), None)
                            if item and values and isinstance(values[0], int):
                                self.store.notify('linux:' + str(values[0]), *item)
                    except (ValueError, TypeError, AttributeError, KeyError):
                        continue
            except (RuntimeError, OSError, subprocess.TimeoutExpired):
                pass
            finally:
                if process and process.poll() is None:
                    process.terminate()
            time.sleep(3)


class Hub(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, address, store, config):
        self.store, self.config = store, config
        self.attempts = {}
        super().__init__(address, Handler)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def send_json(self, status, data):
        encoded = json.dumps(data, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header('Content-Type', 'application/json; charset=utf-8')
        self.send_header('Content-Length', str(len(encoded)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        self.wfile.write(encoded)

    def authorized(self):
        return hmac.compare_digest(self.headers.get('Authorization', ''), 'Bearer ' + self.server.config['token'])

    @staticmethod
    def usb_link():
        try:
            esp_serial.find_port()
            return True
        except esp_serial.UploadError:
            return False

    def esp_page(self, name=None):
        # v2.7: USB serial when the ESP is plugged into this PC, otherwise Wi-Fi.
        if self.usb_link():
            return esp_serial.page(name)
        return esp_wifi.page(self.server.store.esp_host, self.server.config['token'], name)

    def do_GET(self):
        route = self.path.split('?')[0]
        if route == '/':
            body = (ROOT / 'web/index.html').read_bytes()
            self.send_response(200)
            self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if route == '/api/bootstrap' and self.client_address[0] in ('127.0.0.1', '::1'):
            return self.send_json(200, {'token': self.server.config['token'], 'pair_code': self.server.config['pair_code']})
        if route == '/health':
            return self.send_json(200, {'ok': True})
        if not self.authorized():
            return self.send_json(401, {'error': 'Eşleştirme gerekiyor.'})
        if route in ('/api/art', '/api/lyrics'):
            # Cover: raw RGB565 LE (now_playing.ART square). Lyrics: ASCII text.
            # Only for the current track, addressed by the id from /api/state.
            wanted = self.path.partition('id=')[2][:12]
            resolved = self.server.store.art.lookup(now_playing.ArtWorker.key_of(self.server.store.media)) \
                if self.server.store.art else None
            id_index, body_index = (0, 1) if route == '/api/art' else (4, 5)
            if not resolved or not resolved[body_index] or resolved[id_index] != wanted:
                return self.send_json(404, {'error': 'Bulunamadı.'})
            self.send_response(200)
            self.send_header('Content-Type', 'application/octet-stream')
            self.send_header('Content-Length', str(len(resolved[body_index])))
            self.end_headers()
            self.wfile.write(resolved[body_index])
            return
        if route == '/api/page':
            try:
                return self.send_json(200, {'page': self.esp_page()})
            except (esp_serial.UploadError, OSError) as error:
                return self.send_json(502, {'error': str(error)})
        if route == '/api/settings':
            return self.send_json(200, self.server.store.settings.get())
        if route == '/api/dev-settings':
            return self.send_json(200, self.server.store.dev_settings.public())
        if route == '/api/state':
            if self.headers.get('X-ESP-Device') == 'JC4827W543':
                self.server.store.last_device = time.time()
                self.server.store.esp_host = self.client_address[0]
            return self.send_json(200, self.server.store.snapshot())
        self.send_json(404, {'error': 'Bulunamadı.'})

    def upload_wallpaper(self):
        # Binary JPEG body, already cropped/encoded by the panel. Sent to the
        # ESP over USB serial, or over Wi-Fi when no cable is plugged in (v2.7).
        if not self.authorized():
            return self.send_json(401, {'error': 'Eşleştirme gerekiyor.'})
        try:
            length = int(self.headers.get('Content-Length', '0'))
        except ValueError:
            length = 0
        if length < 64 or length > esp_serial.MAX_BYTES:
            return self.send_json(413, {'error': 'Resim 1 MB sınırını aşıyor.'})
        data = self.rfile.read(length)
        name = time.strftime('u-%Y%m%d-%H%M%S') + f'-{secrets.token_hex(2)}.jpg'
        try:
            if self.usb_link():
                index, total, load_ms = esp_serial.send_wallpaper(name, data)
            else:  # v2.7: no USB cable to this PC -> over Wi-Fi
                index, total, load_ms = esp_wifi.send_wallpaper(self.server.store.esp_host, self.server.config['token'], name, data)
        except (esp_serial.UploadError, OSError) as error:
            return self.send_json(502, {'error': str(error)})
        if isinstance(load_ms, str):  # same picture already on the SD card; nothing was added
            return self.send_json(200, {'name': load_ms, 'index': index, 'total': total, 'duplicate': True, 'bytes': len(data)})
        self.send_json(200, {'name': name, 'index': index, 'total': total, 'load_ms': load_ms, 'bytes': len(data)})

    def do_POST(self):
        if self.path == '/api/wallpaper':
            return self.upload_wallpaper()
        try:
            length = int(self.headers.get('Content-Length', '0'))
            if length < 1 or length > 8192:
                return self.send_json(413, {'error': 'İstek boyutu geçersiz.'})
            command = json.loads(self.rfile.read(length))
            if not isinstance(command, dict):
                raise ValueError('JSON object required')
        except (ValueError, json.JSONDecodeError):
            return self.send_json(400, {'error': 'Geçersiz istek.'})
        if self.path == '/api/pair':
            ip = self.client_address[0]
            attempts = [t for t in self.server.attempts.get(ip, []) if time.time() - t < 60]
            if len(self.server.attempts) > 256:  # forget idle addresses so the table cannot grow without bound
                self.server.attempts = {k: v for k, v in self.server.attempts.items() if v and time.time() - v[-1] < 60}
            if len(attempts) >= 8:
                return self.send_json(429, {'error': 'Bir dakika bekleyin.'})
            self.server.attempts[ip] = attempts + [time.time()]
            if not hmac.compare_digest(str(command.get('code', '')), self.server.config['pair_code']):
                return self.send_json(403, {'error': 'Eşleştirme kodu yanlış.'})
            return self.send_json(200, {'token': self.server.config['token']})
        if not self.authorized():
            return self.send_json(401, {'error': 'Eşleştirme gerekiyor.'})
        try:
            if self.path == '/api/page':
                try:
                    return self.send_json(200, {'page': self.esp_page(str(command.get('page', '')))})
                except (esp_serial.UploadError, OSError) as error:
                    return self.send_json(502, {'error': str(error)})
            if self.path == '/api/settings':
                return self.send_json(200, self.server.store.settings.update(command))
            if self.path == '/api/dev-settings':
                return self.send_json(200, self.server.store.dev_settings.update(command))
            if self.path != '/api/action':
                return self.send_json(404, {'error': 'Bulunamadı.'})
            if command.get('type') == 'hid':  # v2.7: ESP keys over Wi-Fi; small reply, no snapshot
                event = str(command.get('event_id', ''))[:100]
                seen = self.server.store.hid_seen
                if not event or event not in seen:  # a retried request must not type twice
                    seen.append(event); del seen[:-64]
                    hid_inject.tap(command.get('mods', 0), command.get('key', 0), command.get('consumer', 0))
                return self.send_json(200, {'ok': True})
            if command.get('type') == 'test_notification':
                self.server.store.notify('test:' + secrets.token_hex(8), 'ESP Dashboard',
                                         'Bağlantı testi', 'Bu kartı sağa veya sola kaydırarak kapatabilirsin.')
            elif command.get('type') in ('media_toggle', 'media_previous', 'media_next'):
                name = self.server.store.media['service']
                if not name:
                    raise ValueError('Etkin medya oynatıcısı bulunamadı.')
                method = {'media_toggle': 'PlayPause', 'media_previous': 'Previous', 'media_next': 'Next'}[command['type']]
                call(name, '/org/mpris/MediaPlayer2', 'org.mpris.MediaPlayer2.Player', method)
            else:
                self.server.store.action(command)
            self.send_json(200, self.server.store.snapshot())
        except (ValueError, TypeError, RuntimeError, OSError, subprocess.TimeoutExpired) as error:
            self.send_json(400, {'error': str(error)})


def load_config(directory):
    directory.mkdir(parents=True, exist_ok=True)
    directory.chmod(0o700)
    path = directory / 'config.json'
    if not path.exists():
        path.write_text(json.dumps({'token': secrets.token_hex(24), 'pair_code': f'{secrets.randbelow(1000000):06d}'}))
        path.chmod(0o600)
    return json.loads(path.read_text())


def discovery(store, config, port):
    # Reply to a nonce with an authenticated endpoint. A LAN peer cannot
    # substitute its own HTTP endpoint and collect the device's bearer key.
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(('', 8766))
    while True:
        try:
            packet, client = sock.recvfrom(512)
            msg = json.loads(packet)
            nonce = str(msg.get('nonce', ''))[:40]
            if msg.get('type') != 'esp-dashboard-discover' or not nonce:
                continue
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as route:
                route.connect(client)
                ip = route.getsockname()[0]
            signed = f'{nonce}|{ip}|{port}'
            signature = hmac.new(config['token'].encode(), signed.encode(), hashlib.sha256).hexdigest()
            sock.sendto(json.dumps({'nonce': nonce, 'host': ip, 'port': port, 'signature': signature}).encode(), client)
        except (ValueError, OSError):
            time.sleep(.1)


def refresh_weather(store):
    # Fixed Warsaw coordinates; no IP geolocation or per-device location data.
    url = ('https://api.open-meteo.com/v1/forecast?latitude=52.2297&longitude=21.0122'
           '&current=temperature_2m,weather_code,is_day&timezone=Europe%2FWarsaw&forecast_days=1')
    with urlopen(url, timeout=8) as response:
        current = json.load(response)['current']
    temperature = float(current['temperature_2m'])
    code = int(current['weather_code'])
    if not math.isfinite(temperature) or not -90 <= temperature <= 60 or not 0 <= code <= 99:
        raise ValueError('Invalid weather data')
    weather = {'location': 'WAW', 'temperature': round(temperature), 'code': code,
               'day': bool(current['is_day']), 'updated': time.time()}
    with store.lock:
        store.weather = weather
        store.data['rev'] += 1


def weather_worker(store):
    while True:
        try:
            refresh_weather(store)
            delay = 900
        except (OSError, ValueError, KeyError, TypeError):
            delay = 60  # Keep last success for up to 30 minutes, then mark stale.
        time.sleep(delay)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--host', default='0.0.0.0')
    parser.add_argument('--port', type=int, default=8765)
    parser.add_argument('--data-dir', type=Path, default=Path.home() / '.local/share/esp-dashboard')
    args = parser.parse_args()
    config = load_config(args.data_dir)
    store = Store(args.data_dir / 'state.json')
    store.system = system_stats.SystemMonitor().start()
    store.art = now_playing.ArtWorker(store)
    store.art.start()
    store.claude = claude_usage.ClaudeMonitor()
    store.claude.start()
    store.settings = activity.Settings(args.data_dir / 'v21-settings.json')
    store.pager = activity.AutoPager(store, store.settings, store.claude)
    store.pager.start()
    store.dev_settings = dev_feeds.DevSettings(args.data_dir / 'dev-settings.json')
    store.github = dev_feeds.GitHubFeed(store.dev_settings, store.notify)
    store.calendar = dev_feeds.CalendarFeed(store.dev_settings, store.notify)
    dev_feeds.DevWorker(store.dev_settings, store.github, store.calendar).start()
    Integrations(store).start()
    DesktopNotifications(store).start()
    threading.Thread(target=weather_worker, args=(store,), daemon=True).start()
    threading.Thread(target=discovery, args=(store, config, args.port), daemon=True).start()
    server = Hub((args.host, args.port), store, config)
    logging.warning('ESP dashboard ready: http://127.0.0.1:%d', args.port)
    server.serve_forever()


if __name__ == '__main__':
    main()
