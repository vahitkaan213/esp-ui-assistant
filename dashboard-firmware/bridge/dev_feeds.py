"""Developer feeds for the ESP "git" and "cal" pages (ESP UI v2.4).

GitHub (research 2026-11-23: CI status lights, Stream Deck GitHub plugins):
- CI: latest GitHub Actions run of the configured repos (default: the 5 most
  recently pushed repos of the user).
- PRs: open PRs waiting for the user's review, and the user's own open PRs.
- Contributions: the public yearly graph (github.com/users/<u>/contributions),
  levels 0..4, no token needed.
A token is optional; without one only public data is visible and the poll
interval is longer (unauthenticated API limit is 60 requests/hour).

Calendar: an iCal URL (Google "secret address in iCal format", webcal://, or a
local .ics path). Minimal RFC 5545 reader: VEVENT, DATE / DATE-TIME (UTC, TZID,
floating), RRULE (DAILY/WEEKLY/MONTHLY/YEARLY, INTERVAL, COUNT, UNTIL, BYDAY for
weekly), EXDATE, RECURRENCE-ID overrides, cancelled events skipped.

Both feeds can post a notification card: a CI run that turns failed, and a
meeting 5 minutes before it starts. Standard library only.
"""
import json
import re
import threading
import time
import unicodedata
from datetime import date, datetime, timedelta, timezone
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.parse import quote
from urllib.request import Request, urlopen

try:
    from zoneinfo import ZoneInfo
except ImportError:  # pragma: no cover
    ZoneInfo = None

LOCAL_TZ = 'Europe/Warsaw'
UA = 'esp-dashboard-bridge'
DEFAULTS = {'github': {'user': '', 'token': '', 'repos': []}, 'calendar': {'url': ''}}


def ascii_text(value, limit=80):
    # NFKD has no decomposition for ł/Ł/ø/đ (USOS: "Stokłosy"), so map them by hand.
    value = str(value).translate(str.maketrans({'ı': 'i', 'İ': 'I', 'ş': 's', 'Ş': 'S', 'ğ': 'g', 'Ğ': 'G',
                                                'ł': 'l', 'Ł': 'L', 'ø': 'o', 'Ø': 'O', 'đ': 'd', 'Đ': 'D'}))
    return ' '.join(unicodedata.normalize('NFKD', value).encode('ascii', 'ignore').decode().split())[:limit]


class DevSettings:
    """dev-settings.json (0600). The token is write-only: never returned to the panel."""

    def __init__(self, path):
        self.path = Path(path)
        self.lock = threading.Lock()
        self.data = json.loads(json.dumps(DEFAULTS))
        self.version = 0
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

    def public(self):
        d = self.get()
        url = d['calendar']['url']
        return {'github': {'user': d['github']['user'], 'repos': d['github']['repos'],
                           'token_set': bool(d['github']['token'])},
                'calendar': {'url_set': bool(url), 'url_hint': (url[:24] + '…') if len(url) > 24 else url}}

    def update(self, change):
        gh = change.get('github') if isinstance(change.get('github'), dict) else {}
        cal = change.get('calendar') if isinstance(change.get('calendar'), dict) else {}
        with self.lock:
            if 'user' in gh:
                user = str(gh['user']).strip().lstrip('@')
                if user and not re.fullmatch(r'[A-Za-z0-9](?:[A-Za-z0-9-]{0,38})', user):
                    raise ValueError('GitHub kullanıcı adı geçersiz.')
                self.data['github']['user'] = user
            if 'repos' in gh:
                raw = gh['repos'] if isinstance(gh['repos'], list) else str(gh['repos']).replace(',', ' ').split()
                repos = []
                for item in raw:
                    item = str(item).strip()
                    if not item:
                        continue
                    if not re.fullmatch(r'[A-Za-z0-9-]+/[A-Za-z0-9._-]+', item):
                        raise ValueError(f'Repo "{item}" sahip/ad biçiminde olmalı.')
                    repos.append(item)
                self.data['github']['repos'] = repos[:5]
            if gh.get('clear_token'):
                self.data['github']['token'] = ''
            elif str(gh.get('token', '')).strip():
                self.data['github']['token'] = str(gh['token']).strip()
            if cal.get('clear'):
                self.data['calendar']['url'] = ''
            elif str(cal.get('url', '')).strip():
                url = str(cal['url']).strip()
                if url.startswith('webcal://'):
                    url = 'https://' + url[len('webcal://'):]
                if not (url.startswith('https://') or url.startswith('http://') or url.startswith('/')):
                    raise ValueError('Takvim adresi https://, webcal:// ya da yerel .ics yolu olmalı.')
                self.data['calendar']['url'] = url
            temp = self.path.with_suffix('.tmp')
            temp.write_text(json.dumps(self.data))
            temp.chmod(0o600)
            temp.replace(self.path)
            self.version += 1
        return self.public()


# ---------------------------------------------------------------- GitHub

def run_state(run):
    status, conclusion = run.get('status'), run.get('conclusion')
    if status in ('queued', 'waiting', 'requested', 'pending'):
        return 'queued'
    if status != 'completed':
        return 'running'
    return {'success': 'ok', 'failure': 'fail', 'timed_out': 'fail', 'startup_failure': 'fail',
            'cancelled': 'cancel', 'skipped': 'skip', 'neutral': 'ok', 'action_required': 'fail'}.get(conclusion, 'none')


def epoch(stamp):
    try:
        return datetime.fromisoformat(str(stamp).replace('Z', '+00:00')).timestamp()
    except ValueError:
        return 0


_CELL = re.compile(r'<td\b[^>]*?data-date="(\d{4}-\d{2}-\d{2})"[^>]*?data-level="(\d)"')
_TOTAL = re.compile(r'([\d,]+)\s+contributions?\s+in the last year')


def parse_contributions(html, today=None):
    """Return (levels string oldest..today, total). One char per day, '0'..'4'."""
    cells = {}
    for day, level in _CELL.findall(html):
        cells[day] = min(4, int(level))
    if not cells:
        raise ValueError('contribution graph not found')
    today = today or date.today().isoformat()
    days = sorted(d for d in cells if d <= today)
    total = _TOTAL.search(html)
    return ''.join(str(cells[d]) for d in days)[-371:], int(total.group(1).replace(',', '')) if total else -1


class GitHubFeed:
    def __init__(self, settings, notify=None, fetch=None):
        self.settings, self.notify = settings, notify
        self.fetch = fetch or self._fetch
        self.lock = threading.Lock()
        self.state = {'configured': False}
        self.last_runs = {}  # repo -> (run id, state) for failure notifications

    def _fetch(self, url, token='', accept='application/vnd.github+json'):
        headers = {'User-Agent': UA, 'Accept': accept}
        if token and url.startswith('https://api.github.com/'):
            headers['Authorization'] = 'Bearer ' + token
        with urlopen(Request(url, headers=headers), timeout=10) as response:
            body = response.read()
        return body.decode('utf-8', 'replace')

    def api(self, path, token):
        return json.loads(self.fetch('https://api.github.com' + path, token))

    def refresh(self, now=None):
        now = now or time.time()
        cfg = self.settings.get()['github']
        user, token = cfg['user'], cfg['token']
        if not user:
            with self.lock:
                self.state = {'configured': False}
            return
        errors = []
        # A failed section keeps its last good data (a rate limit or a short outage must
        # not blank the page); the error is reported next to it and the age keeps growing.
        with self.lock:
            prev = self.state if self.state.get('configured') and self.state.get('user') == ascii_text(user, 39) else {}
        prev_ci = {c['repo']: c for c in prev.get('ci', [])}
        repos = list(cfg['repos'])
        if not repos:
            try:
                path = ('/user/repos?sort=pushed&per_page=5&affiliation=owner' if token
                        else f'/users/{quote(user)}/repos?sort=pushed&per_page=5')
                repos = [r['full_name'] for r in self.api(path, token) if not r.get('archived')][:5]
            except (OSError, ValueError, KeyError, TypeError) as error:
                errors.append(self._why(error))
                repos = []
        ci = [] if repos else list(prev.get('ci', []))
        for full in repos:
            try:
                runs = self.api(f'/repos/{full}/actions/runs?per_page=1', token).get('workflow_runs', [])
            except (OSError, ValueError, KeyError, TypeError) as error:
                errors.append(self._why(error))
                old = prev_ci.get(ascii_text(full.split('/', 1)[1], 22))
                if old:
                    ci.append(old)
                continue
            name = full.split('/', 1)[1]
            if not runs:
                ci.append({'repo': ascii_text(name, 22), 'workflow': '', 'branch': '', 'state': 'none', 'at': 0})
                continue
            run = runs[0]
            item = {'repo': ascii_text(name, 22), 'workflow': ascii_text(run.get('name', ''), 22),
                    'branch': ascii_text(run.get('head_branch') or '', 18), 'state': run_state(run),
                    'at': int(epoch(run.get('updated_at') or run.get('created_at') or ''))}
            ci.append(item)
            previous = self.last_runs.get(full)
            self.last_runs[full] = (run.get('id'), item['state'])
            if (self.notify and previous is not None and item['state'] == 'fail'
                    and previous != (run.get('id'), 'fail')):
                self.notify(f'ci:{full}:{run.get("id")}', 'GitHub Actions', f'{name}: CI failed',
                            f'{run.get("name", "")} @ {run.get("head_branch", "")}')
        prs = {'review': -1, 'mine': -1, 'items': []}
        pr_failed = False
        for key, query in (('review', f'is:pr is:open review-requested:{user} archived:false'),
                           ('mine', f'is:pr is:open author:{user} archived:false')):
            try:
                found = self.api('/search/issues?per_page=3&sort=updated&q=' + quote(query), token)
                prs[key] = int(found.get('total_count', 0))
                for pr in found.get('items', [])[:3]:
                    if len(prs['items']) >= 4:
                        break
                    repo = pr.get('repository_url', '').rsplit('/', 1)[-1]
                    prs['items'].append({'repo': ascii_text(repo, 18), 'title': ascii_text(pr.get('title', ''), 56),
                                         'number': int(pr.get('number', 0)), 'review': key == 'review'})
            except (OSError, ValueError, KeyError, TypeError) as error:
                errors.append(self._why(error))
                pr_failed = True
        if pr_failed and prev.get('prs'):
            prs = prev['prs']
        contrib, total = prev.get('contrib', ''), prev.get('contrib_total', -1)
        try:
            html = self.fetch(f'https://github.com/users/{quote(user)}/contributions', '', 'text/html')
            contrib, total = parse_contributions(html, datetime.now(_tz(LOCAL_TZ)).date().isoformat())
        except (OSError, ValueError) as error:
            errors.append(self._why(error))
        # 'updated' only moves when everything succeeded, so the page's age shows how old
        # the oldest part of the data may be.
        with self.lock:
            self.state = {'configured': True, 'user': ascii_text(user, 39), 'token': bool(token),
                          'ci': ci, 'prs': prs, 'contrib': contrib, 'contrib_total': total,
                          'updated': prev.get('updated', 0) if errors else now, 'error': errors[0] if errors else ''}

    @staticmethod
    def _why(error):
        if isinstance(error, HTTPError):
            return {401: 'token invalid', 403: 'rate limited', 404: 'not found'}.get(error.code, f'http {error.code}')
        if isinstance(error, URLError):
            return 'offline'
        if isinstance(error, FileNotFoundError):
            return 'file not found'
        if isinstance(error, (TimeoutError, ConnectionError)):
            return 'offline'
        if isinstance(error, ValueError):
            return 'bad data'
        return type(error).__name__[:20]

    def snapshot(self, now=None):
        with self.lock:
            state = json.loads(json.dumps(self.state))
        if state.get('configured'):
            state['age'] = int((now or time.time()) - state.get('updated', 0)) if state.get('updated') else -1
        return state


# ---------------------------------------------------------------- iCal

def _tz(name):
    if ZoneInfo:
        try:
            return ZoneInfo(name)
        except Exception:
            pass
    return timezone.utc


def unfold(text):
    lines = []
    for raw in text.replace('\r\n', '\n').replace('\r', '\n').split('\n'):
        if raw[:1] in (' ', '\t') and lines:
            lines[-1] += raw[1:]
        elif raw:
            lines.append(raw)
    return lines


def parse_line(line):
    head, _, value = line.partition(':')
    name, *params = head.split(';')
    opts = {}
    for p in params:
        k, _, v = p.partition('=')
        opts[k.upper()] = v.strip('"')
    return name.upper(), opts, value


def unescape(value):
    return value.replace('\\n', ' ').replace('\\N', ' ').replace('\\,', ',').replace('\\;', ';').replace('\\\\', '\\')


def parse_dt(value, opts, local):
    """Return (aware datetime, all_day)."""
    value = value.strip()
    if opts.get('VALUE') == 'DATE' or re.fullmatch(r'\d{8}', value):
        d = datetime.strptime(value[:8], '%Y%m%d')
        return d.replace(tzinfo=local), True
    if value.endswith('Z'):
        return datetime.strptime(value[:15], '%Y%m%dT%H%M%S').replace(tzinfo=timezone.utc), False
    tz = _tz(opts['TZID']) if 'TZID' in opts else local
    if tz is timezone.utc and 'TZID' in opts:  # unknown (e.g. Windows) zone name: assume local
        tz = local
    return datetime.strptime(value[:15], '%Y%m%dT%H%M%S').replace(tzinfo=tz), False


WEEKDAYS = {'MO': 0, 'TU': 1, 'WE': 2, 'TH': 3, 'FR': 4, 'SA': 5, 'SU': 6}


def _add_months(dt, months):
    month = dt.month - 1 + months
    year = dt.year + month // 12
    month = month % 12 + 1
    try:
        return dt.replace(year=year, month=month)
    except ValueError:
        return None  # e.g. Jan 31 + 1 month: RFC 5545 skips invalid dates


def expand(start, rule, until_window, local):
    """Yield occurrence starts of an RRULE (subset) up to until_window."""
    parts = dict(p.split('=', 1) for p in rule.split(';') if '=' in p)
    freq = parts.get('FREQ', '').upper()
    interval = max(1, int(parts.get('INTERVAL', '1') or 1))
    count = int(parts['COUNT']) if parts.get('COUNT', '').isdigit() else None
    until = None
    if 'UNTIL' in parts:
        until, _ = parse_dt(parts['UNTIL'], {}, local)
    days = [WEEKDAYS[d[-2:]] for d in parts.get('BYDAY', '').split(',') if d[-2:] in WEEKDAYS]
    emitted, step = 0, 0
    while step < 3000:
        if freq == 'DAILY':
            candidates = [start + timedelta(days=step * interval)]
        elif freq == 'WEEKLY':
            week = start + timedelta(weeks=step * interval)
            monday = week - timedelta(days=week.weekday())
            candidates = sorted(monday + timedelta(days=d) for d in (days or [start.weekday()]))
            candidates = [c for c in candidates if c >= start]
        elif freq == 'MONTHLY':
            candidates = [c for c in [_add_months(start, step * interval)] if c]
        elif freq == 'YEARLY':
            candidates = [c for c in [_add_months(start, 12 * step * interval)] if c]
        else:
            return
        step += 1
        for occ in candidates:
            if (until and occ > until) or (count is not None and emitted >= count) or occ > until_window:
                return
            emitted += 1
            yield occ


def parse_ics(text, now, days=8, local_name=LOCAL_TZ):
    """Events overlapping [now - 1 day, now + days], sorted by start."""
    local = _tz(local_name)
    window_end = datetime.fromtimestamp(now, timezone.utc) + timedelta(days=days)
    window_start = datetime.fromtimestamp(now, timezone.utc) - timedelta(days=1)
    events, overrides = [], {}
    current = None
    for line in unfold(text):
        if line == 'BEGIN:VEVENT':
            current = {'exdates': set()}
            continue
        if line == 'END:VEVENT':
            if current and 'start' in current:
                if 'recurrence_id' in current:
                    overrides[(current.get('uid'), current['recurrence_id'])] = current
                else:
                    events.append(current)
            current = None
            continue
        if current is None:
            continue
        name, opts, value = parse_line(line)
        try:
            if name == 'DTSTART':
                current['start'], current['all_day'] = parse_dt(value, opts, local)
            elif name == 'DTEND':
                current['end'], _ = parse_dt(value, opts, local)
            elif name == 'DURATION':
                m = re.fullmatch(r'P(?:(\d+)W)?(?:(\d+)D)?(?:T(?:(\d+)H)?(?:(\d+)M)?(?:(\d+)S)?)?', value.strip())
                if m:
                    w, d, h, mi, s = (int(x or 0) for x in m.groups())
                    current['duration'] = timedelta(weeks=w, days=d, hours=h, minutes=mi, seconds=s)
            elif name == 'SUMMARY':
                current['title'] = unescape(value)
            elif name == 'LOCATION':
                current['where'] = unescape(value)
            elif name == 'DESCRIPTION':
                # USOS puts the room in the description ("Sala: 134 (Comp. Room)\n...") and only
                # the campus address in LOCATION; the room is what matters on the desk.
                m = re.search(r'(?:Sala|Room|Raum)\s*:\s*(.+?)(?:\\n|$)', value)
                if m:
                    current['room'] = unescape(m.group(1)).strip()
            elif name == 'UID':
                current['uid'] = value
            elif name == 'RRULE':
                current['rrule'] = value
            elif name == 'STATUS':
                current['status'] = value.upper()
            elif name == 'EXDATE':
                for item in value.split(','):
                    current['exdates'].add(parse_dt(item, opts, local)[0].timestamp())
            elif name == 'RECURRENCE-ID':
                current['recurrence_id'] = parse_dt(value, opts, local)[0].timestamp()
        except ValueError:
            continue
    out = []

    def emit(ev, start):
        if ev.get('status') == 'CANCELLED':
            return
        if 'end' in ev:
            length = ev['end'] - ev['start']
        else:
            length = ev.get('duration', timedelta(days=1) if ev.get('all_day') else timedelta(0))
        end = start + length
        if end < window_start or start > window_end:
            return
        out.append({'title': ascii_text(ev.get('title', '(no title)'), 46) or '(no title)',
                    'where': ascii_text(ev.get('room') or ev.get('where', ''), 30),
                    'start': int(start.timestamp()), 'end': int(end.timestamp()),
                    'all_day': bool(ev.get('all_day'))})

    for ev in events:
        if 'rrule' in ev:
            for occ in expand(ev['start'], ev['rrule'], window_end, local):
                key = (ev.get('uid'), occ.timestamp())
                if occ.timestamp() in ev['exdates']:
                    continue
                if key in overrides:
                    o = overrides.pop(key)
                    emit(o, o['start'])
                else:
                    emit(ev, occ)
        else:
            emit(ev, ev['start'])
    for o in overrides.values():  # moved instance whose original fell outside the window
        emit(o, o['start'])
    out.sort(key=lambda e: (e['start'], e['title']))
    return out


class CalendarFeed:
    def __init__(self, settings, notify=None, fetch=None):
        self.settings, self.notify = settings, notify
        self.fetch = fetch or self._fetch
        self.lock = threading.Lock()
        self.text, self.fetched, self.error = '', 0, ''
        self.events = []
        self.reminded = set()
        self.url = ''

    @staticmethod
    def _fetch(url):
        if url.startswith('/'):
            return Path(url).read_text(encoding='utf-8', errors='replace')
        with urlopen(Request(url, headers={'User-Agent': UA}), timeout=15) as response:
            return response.read(4 * 1024 * 1024).decode('utf-8', 'replace')

    def refresh(self, now=None):
        now = now or time.time()
        url = self.settings.get()['calendar']['url']
        if not url:
            with self.lock:
                self.text, self.events, self.error, self.fetched = '', [], '', 0
            return
        if url != self.url:  # another calendar: never show the old one's events under it
            with self.lock:
                self.url, self.text, self.events, self.error, self.fetched = url, '', [], '', 0
        try:
            text = self.fetch(url)
            if 'BEGIN:VCALENDAR' not in text:
                raise ValueError('not an iCal file')
            events = parse_ics(text, now)
            with self.lock:
                self.text, self.events, self.error, self.fetched = text, events, '', now
        except (OSError, ValueError) as error:
            with self.lock:
                self.error = GitHubFeed._why(error)

    def tick(self, now=None):
        """Reminder 5 min before each event (once). Called every few seconds."""
        now = now or time.time()
        with self.lock:
            events = list(self.events)
        for ev in events:
            key = (ev['title'], ev['start'])
            if not ev['all_day'] and 0 < ev['start'] - now <= 300 and key not in self.reminded:
                self.reminded.add(key)
                if self.notify:
                    at = datetime.fromtimestamp(ev['start'], _tz(LOCAL_TZ)).strftime('%H:%M')
                    self.notify(f'cal:{ev["start"]}:{ev["title"]}', 'Calendar', ev['title'],
                                f'in 5 min - {at}' + (f' - {ev["where"]}' if ev['where'] else ''))
        self.reminded = {k for k in self.reminded if k[1] > now - 86400}

    def snapshot(self, now=None):
        now = now or time.time()
        with self.lock:
            if not self.settings.get()['calendar']['url']:
                return {'configured': False}
            upcoming = [e for e in self.events if e['end'] > now][:8]
            return {'configured': True, 'valid': bool(self.fetched), 'error': self.error,
                    'age': int(now - self.fetched) if self.fetched else -1, 'events': upcoming}


class DevWorker(threading.Thread):
    """Polls GitHub (5 min with token, 10 min without) and the calendar (10 min)."""

    def __init__(self, settings, github, calendar):
        super().__init__(daemon=True)
        self.settings, self.github, self.calendar = settings, github, calendar

    def run(self):
        next_gh = next_cal = 0
        seen = -1
        while True:
            now = time.time()
            if self.settings.version != seen:  # settings changed in the web panel: refresh at once
                seen, next_gh, next_cal = self.settings.version, 0, 0
            if now >= next_gh:
                try:
                    self.github.refresh(now)
                except Exception:
                    pass
                next_gh = now + (300 if self.settings.get()['github']['token'] else 600)
            if now >= next_cal:
                try:
                    self.calendar.refresh(now)
                except Exception:
                    pass
                next_cal = now + 600
            try:
                self.calendar.tick(now)
            except Exception:
                pass
            time.sleep(5)
