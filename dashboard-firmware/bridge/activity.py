"""Smart page order and v2.1 settings for the ESP (ESP UI v2.1).

The PC decides *what* page fits the moment; the ESP only follows a change of
suggestion after 90 s without touches (see clock_page.h). Rules, first match wins:
  game running   -> info        (Steam game: a 'SteamLaunch AppId=N' process)
  music playing  -> nowplaying
  Claude working -> claude
  pomodoro on    -> dashboard
  otherwise      -> clock
A candidate must hold for STABLE_S before it becomes the suggestion, so short
pauses between songs or Claude turns do not flip pages.
"""
import json
import os
import re
import threading
import time
from pathlib import Path

STABLE_S = 20
INTERVAL = 3.0
RULES = ('game', 'media', 'claude', 'pomo')
PAGE_FOR = {'game': 'info', 'media': 'nowplaying', 'claude': 'claude', 'pomo': 'dashboard', 'idle': 'clock'}
DEFAULTS = {
    'auto': {'enabled': False},  # Kaan 2026-11-23: sayfayı yalnız Kaan değiştirir
    'night': {'enabled': True, 'start': 23 * 60, 'end': 7 * 60, 'level': 10},
}
_APPID = re.compile(rb'SteamLaunch\x00(?:.*?\x00)?AppId=(\d+)')


def game_running():
    """True while Steam runs a game (Steam's own client/overlay processes do not count)."""
    for pid in os.listdir('/proc'):
        if not pid.isdigit():
            continue
        try:
            with open(f'/proc/{pid}/cmdline', 'rb') as f:
                cmd = f.read(4096)
        except OSError:
            continue
        if b'SteamLaunch' in cmd:
            match = _APPID.search(cmd)
            if match and int(match.group(1)) > 0:
                return True
    return False


class Settings:
    """Small JSON file next to the bridge state; edited from the web panel."""

    def __init__(self, path):
        self.path = Path(path)
        self.lock = threading.Lock()
        self.data = json.loads(json.dumps(DEFAULTS))
        try:
            saved = json.loads(self.path.read_text())
            for section in DEFAULTS:
                if isinstance(saved.get(section), dict):
                    self.data[section].update(saved[section])
        except (OSError, ValueError):
            pass

    def get(self):
        with self.lock:
            return json.loads(json.dumps(self.data))

    def update(self, change):
        with self.lock:
            auto, night = change.get('auto'), change.get('night')
            auto = auto if isinstance(auto, dict) else {}
            night = night if isinstance(night, dict) else {}
            if 'enabled' in auto:
                self.data['auto']['enabled'] = bool(auto['enabled'])
            if 'enabled' in night:
                self.data['night']['enabled'] = bool(night['enabled'])
            for key in ('start', 'end'):
                if key in night:
                    self.data['night'][key] = max(0, min(1439, int(night[key])))
            if 'level' in night:
                self.data['night']['level'] = max(1, min(255, int(night['level'])))
            temp = self.path.with_suffix('.tmp')
            temp.write_text(json.dumps(self.data))
            temp.replace(self.path)
            return json.loads(json.dumps(self.data))


class AutoPager(threading.Thread):
    def __init__(self, store, settings, claude):
        super().__init__(daemon=True)
        self.store, self.settings, self.claude = store, settings, claude
        self.lock = threading.Lock()
        self.page, self.seq, self.reason = 'clock', 1, 'idle'
        self.candidate, self.since = 'clock', time.time()

    def current_reason(self):
        with self.store.lock:
            playing = bool(self.store.media.get('playing'))
            pomo = bool(self.store.data['pomo'].get('running'))
        claude = self.claude.snapshot() if self.claude else {}
        active = {
            'game': game_running(),
            'media': playing,
            'claude': claude.get('state') == 'working',
            'pomo': pomo,
        }
        return next((rule for rule in RULES if active[rule]), 'idle')

    def step(self, now=None):
        now = now or time.time()
        reason = self.current_reason()
        page = PAGE_FOR[reason]
        if page != self.candidate:
            self.candidate, self.since = page, now
        with self.lock:
            if self.candidate != self.page and now - self.since >= STABLE_S:
                self.page, self.reason, self.seq = self.candidate, reason, self.seq + 1

    def snapshot(self):
        with self.lock:
            return {'enabled': self.settings.get()['auto']['enabled'], 'page': self.page,
                    'seq': self.seq, 'reason': self.reason}

    def run(self):
        while True:
            try:
                self.step()
            except Exception:
                pass
            time.sleep(INTERVAL)
