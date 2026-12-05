"""Claude Code usage for the ESP "claude" page (ESP UI v2.1).

Reads the local Claude Code transcripts (~/.claude/projects/**/*.jsonl)
incrementally; nothing is sent anywhere except the summary numbers to the ESP
on the LAN. Standard library only.

Numbers:
- tokens  = input + cache creation + output (cache *reads* are left out; they
  dwarf everything else and are not new work)
- output  = output tokens only
- window  = tokens of the last 5 hours (Claude's usage windows are 5 h long;
  this is a local count, not the account limit)
- state   = working (transcript written <12 s ago), waiting (last assistant
  turn asked for a tool and nothing followed), idle, off (no session for 30 min)
"""
import collections
import json
import os
import threading
import time
from datetime import datetime
from pathlib import Path

ROOT = Path.home() / '.claude' / 'projects'
INTERVAL = 2.0
KEEP_S = 25 * 3600


def _epoch(stamp):
    try:
        return datetime.fromisoformat(stamp.replace('Z', '+00:00')).timestamp()
    except (AttributeError, ValueError):
        return None


def _short_model(name):
    name = (name or '').replace('claude-', '')
    return name[:22]


class ClaudeMonitor(threading.Thread):
    def __init__(self, root=ROOT):
        super().__init__(daemon=True)
        self.root = Path(root)
        self.lock = threading.Lock()
        self.offsets = {}        # path -> bytes already parsed
        self.messages = {}       # message id -> (epoch, tokens, output, model)
        self.last = {}           # path -> (mtime, kind, stop_reason, cwd)
        self.summary = {'valid': False}

    def _parse(self, path, start):
        kind = stop = cwd = None
        try:
            with open(path, 'rb') as f:
                f.seek(start)
                data = f.read()
        except OSError:
            return start, None
        end = data.rfind(b'\n') + 1          # leave a half-written last line for later
        for raw in data[:end].splitlines():
            try:
                rec = json.loads(raw)
            except ValueError:
                continue
            if not isinstance(rec, dict):
                continue
            cwd = cwd or rec.get('cwd')
            rtype = rec.get('type')
            if rtype not in ('assistant', 'user'):
                continue
            kind = rtype
            msg = rec.get('message') if isinstance(rec.get('message'), dict) else {}
            if rtype == 'assistant':
                stop = msg.get('stop_reason') or stop
                usage = msg.get('usage')
                ts = _epoch(rec.get('timestamp'))
                if isinstance(usage, dict) and ts:
                    out = int(usage.get('output_tokens') or 0)
                    total = out + int(usage.get('input_tokens') or 0) + int(usage.get('cache_creation_input_tokens') or 0)
                    key = msg.get('id') or rec.get('uuid') or f'{path}:{ts}'
                    self.messages[key] = (ts, total, out, msg.get('model', ''))
            else:
                stop = None
        return start + end, (kind, stop, cwd)

    def scan(self, now=None):
        now = now or time.time()
        try:
            files = list(self.root.glob('**/*.jsonl'))
        except OSError:
            files = []
        for path in files:
            try:
                st = path.stat()
            except OSError:
                continue
            if now - st.st_mtime > KEEP_S:
                continue
            key = str(path)
            start = self.offsets.get(key, 0)
            if st.st_size < start:            # rewritten file: parse again
                start = 0
            if st.st_size == start:
                continue
            self.offsets[key], info = self._parse(path, start)
            if info:
                old = self.last.get(key, (0, None, None, None))
                # project = the directory the session was started in (first cwd seen)
                self.last[key] = (st.st_mtime, info[0] or old[1], info[1] if info[0] else old[2], old[3] or info[2])
        cutoff = now - KEEP_S
        self.messages = {k: v for k, v in self.messages.items() if v[0] >= cutoff}
        return self.summarize(now)

    def summarize(self, now):
        midnight = datetime.fromtimestamp(now).replace(hour=0, minute=0, second=0, microsecond=0).timestamp()
        values = list(self.messages.values())
        today = [v for v in values if v[0] >= midnight]
        hour_end = now - now % 3600 + 3600
        hist = [0] * 24
        for ts, _total, out, _model in values:
            slot = int((hour_end - ts) // 3600)
            if 0 <= slot < 24:
                hist[23 - slot] += out
        peak = max(hist)
        newest = max(self.last.values(), key=lambda v: v[0], default=None)
        age = now - newest[0] if newest else None
        if newest is None or age > 1800:
            state = 'off'
        elif age < 12:
            state = 'working'
        elif newest[1] == 'assistant' and newest[2] == 'tool_use' and age < 900:
            state = 'waiting'
        else:
            state = 'idle'
        latest_model = max(values, key=lambda v: v[0])[3] if values else ''
        summary = {
            'valid': True,
            'state': state,
            'sessions': sum(1 for v in self.last.values() if now - v[0] < 600),
            'today_tokens': sum(v[1] for v in today),
            'today_output': sum(v[2] for v in today),
            'window_tokens': sum(v[1] for v in values if v[0] >= now - 5 * 3600),
            'messages_today': len(today),
            'rate': sum(v[2] for v in values if v[0] >= now - 60),
            'age': int(age) if age is not None else 4294967295,
            'model': _short_model(latest_model),
            'project': os.path.basename((newest[3] or '').rstrip('/'))[:26] if newest else '',
            'hist': [round(h * 100 / peak) if peak else 0 for h in hist],
            'hist_max': peak,
        }
        with self.lock:
            self.summary = summary
        return summary

    def snapshot(self):
        with self.lock:
            return dict(self.summary)

    def run(self):
        while True:
            try:
                self.scan()
            except Exception:  # never let a malformed transcript kill the bridge
                pass
            time.sleep(INTERVAL)


if __name__ == '__main__':
    print(json.dumps(ClaudeMonitor().scan(), indent=1))
