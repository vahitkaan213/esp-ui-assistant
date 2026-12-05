"""Tests for dev_feeds.py (ESP UI v2.4 git/cal pages). No network."""
import json
import tempfile
import unittest
from datetime import datetime, timezone
from pathlib import Path
from urllib.error import HTTPError

import dev_feeds as d

CAL = """BEGIN:VCALENDAR\r
VERSION:2.0\r
BEGIN:VEVENT\r
UID:standup\r
DTSTART;TZID=Europe/Warsaw:20261116T093000\r
DTEND;TZID=Europe/Warsaw:20261116T094500\r
RRULE:FREQ=WEEKLY;BYDAY=MO,WE,FR\r
EXDATE;TZID=Europe/Warsaw:20261125T093000\r
SUMMARY:Daily standup\r
LOCATION:Meet\r
END:VEVENT\r
BEGIN:VEVENT\r
UID:standup\r
RECURRENCE-ID;TZID=Europe/Warsaw:20261127T093000\r
DTSTART;TZID=Europe/Warsaw:20261127T110000\r
DTEND;TZID=Europe/Warsaw:20261127T111500\r
SUMMARY:Standup (moved)\r
END:VEVENT\r
BEGIN:VEVENT\r
UID:review\r
DTSTART:20261123T130000Z\r
DURATION:PT1H\r
SUMMARY:Code review\\, sprint 4\r
 2\r
END:VEVENT\r
BEGIN:VEVENT\r
UID:holiday\r
DTSTART;VALUE=DATE:20261124\r
DTEND;VALUE=DATE:20261125\r
SUMMARY:Ofis kapalı\r
END:VEVENT\r
BEGIN:VEVENT\r
UID:gone\r
DTSTART:20261124T100000Z\r
DTEND:20261124T110000Z\r
STATUS:CANCELLED\r
SUMMARY:Cancelled\r
END:VEVENT\r
END:VCALENDAR\r
"""
NOW = datetime(2026, 11, 23, 11, 0, tzinfo=timezone.utc).timestamp()  # Mon 12:00 Warsaw


class CalendarTests(unittest.TestCase):
    def test_usos_room_from_description_and_polish_letters(self):
        ics = ('BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nSUMMARY:Lab - Protocols\r\nDTSTART;VALUE=DATE-TIME:20261123T190000\r\n'
               'DTEND;VALUE=DATE-TIME:20261123T205500\r\nUID:sm-1@usos\r\n'
               'DESCRIPTION:Sala: 134 (Comp. Room)\\nVistula University\\n\\nhttp://usosw\r\n eb.example\\n\r\n'
               'LOCATION:Stokłosy 3\\, 02-787 Warszawa\r\nEND:VEVENT\r\nBEGIN:VEVENT\r\nSUMMARY:Łódź trip\r\n'
               'DTSTART;VALUE=DATE-TIME:20261124T100000\r\nUID:x\r\nLOCATION:Stokłosy 3\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n')
        ev = d.parse_ics(ics, NOW)
        self.assertEqual(ev[0]['where'], '134 (Comp. Room)')
        self.assertEqual(datetime.fromtimestamp(ev[0]['start'], d._tz('Europe/Warsaw')).strftime('%H:%M'), '19:00')
        self.assertEqual((ev[1]['title'], ev[1]['where']), ('Lodz trip', 'Stoklosy 3'))

    def test_parse_expand_exdate_override(self):
        events = d.parse_ics(CAL, NOW)
        titles = [(datetime.fromtimestamp(e['start'], d._tz('Europe/Warsaw')).strftime('%a %d %H:%M'), e['title'])
                  for e in events]
        self.assertIn(('Mon 23 09:30', 'Daily standup'), titles)      # earlier today (window keeps 1 day back)
        self.assertIn(('Mon 23 14:00', 'Code review, sprint 42'), titles)  # folded line + escaped comma
        self.assertIn(('Tue 24 00:00', 'Ofis kapali'), titles)
        self.assertNotIn(('Wed 25 09:30', 'Daily standup'), titles)   # EXDATE
        self.assertIn(('Fri 27 11:00', 'Standup (moved)'), titles)    # RECURRENCE-ID
        self.assertNotIn(('Fri 27 09:30', 'Daily standup'), titles)
        self.assertIn(('Mon 30 09:30', 'Daily standup'), titles)
        self.assertFalse(any(t == 'Cancelled' for _, t in titles))
        review = next(e for e in events if e['title'].startswith('Code'))
        self.assertEqual(review['end'] - review['start'], 3600)
        holiday = next(e for e in events if e['all_day'])
        self.assertEqual(holiday['end'] - holiday['start'], 86400)

    def test_feed_snapshot_and_reminder(self):
        with tempfile.TemporaryDirectory() as tmp:
            settings = d.DevSettings(Path(tmp) / 's.json')
            settings.update({'calendar': {'url': 'webcal://example.com/basic.ics'}})
            self.assertEqual(settings.get()['calendar']['url'], 'https://example.com/basic.ics')
            notes = []
            feed = d.CalendarFeed(settings, lambda *a: notes.append(a), fetch=lambda url: CAL)
            feed.refresh(NOW)
            snap = feed.snapshot(NOW)
            self.assertTrue(snap['configured'] and snap['valid'])
            self.assertEqual(snap['events'][0]['title'], 'Code review, sprint 42')  # past standup dropped
            start = snap['events'][0]['start']
            feed.tick(start - 200); feed.tick(start - 100)
            self.assertEqual(len(notes), 1)
            self.assertEqual(notes[0][1], 'Calendar')
            self.assertIn('in 5 min - ', notes[0][3])
            # A new address that fails must not keep showing the previous calendar.
            settings.update({'calendar': {'url': '/nonexistent/cal.ics'}})
            feed.fetch = d.CalendarFeed._fetch
            feed.refresh(NOW)
            snap = feed.snapshot(NOW)
            self.assertEqual((snap['events'], snap['error'], snap['valid']), ([], 'file not found', False))

    def test_dst_keeps_wall_time(self):
        ics = ('BEGIN:VCALENDAR\nBEGIN:VEVENT\nUID:x\nDTSTART;TZID=Europe/Warsaw:20260320T090000\n'
               'DTEND;TZID=Europe/Warsaw:20260320T093000\nRRULE:FREQ=DAILY;COUNT=20\nSUMMARY:x\nEND:VEVENT\nEND:VCALENDAR\n')
        now = datetime(2026, 3, 30, 5, 0, tzinfo=timezone.utc).timestamp()
        for e in d.parse_ics(ics, now):
            self.assertEqual(datetime.fromtimestamp(e['start'], d._tz('Europe/Warsaw')).strftime('%H:%M'), '09:00')


HTML = ''.join(
    f'<td tabindex="0" data-ix="{i}" style="width: 10px" data-date="2026-11-{day:02d}" id="c{i}" data-level="{lvl}" class="x">'
    for i, (day, lvl) in enumerate([(22, 4), (16, 1), (23, 2), (24, 3), (17, 0)])) + '<h2>1,234 contributions\n in the last year</h2>'


class GitHubTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.settings = d.DevSettings(Path(self.tmp.name) / 's.json')

    def tearDown(self):
        self.tmp.cleanup()

    def test_contributions_sorted_by_date_and_future_dropped(self):
        levels, total = d.parse_contributions(HTML, '2026-11-23')
        self.assertEqual(levels, '1042')  # 16,17,22,23; the 24th is in the future
        self.assertEqual(total, 1234)

    def test_settings_validation_and_token_hidden(self):
        with self.assertRaises(ValueError):
            self.settings.update({'github': {'user': 'bad name!'}})
        with self.assertRaises(ValueError):
            self.settings.update({'github': {'repos': 'noslash'}})
        pub = self.settings.update({'github': {'user': '@kaan', 'token': 'ghp_secret', 'repos': 'a/b, c/d'}})
        self.assertEqual(pub['github'], {'user': 'kaan', 'repos': ['a/b', 'c/d'], 'token_set': True})
        self.assertNotIn('ghp_secret', json.dumps(pub))
        self.settings.update({'github': {'token': ''}})  # empty keeps the saved token
        self.assertEqual(self.settings.get()['github']['token'], 'ghp_secret')
        self.assertEqual(oct((Path(self.tmp.name) / 's.json').stat().st_mode & 0o777), '0o600')

    def test_refresh_ci_prs_and_failure_notification(self):
        self.settings.update({'github': {'user': 'kaan'}})
        runs = {'status': 'completed', 'conclusion': 'success', 'id': 1}
        def fetch(url, token='', accept=''):
            if 'contributions' in url:
                return HTML
            if '/users/kaan/repos' in url:
                return json.dumps([{'full_name': 'kaan/esp-ui'}, {'full_name': 'kaan/old', 'archived': True}])
            if '/actions/runs' in url:
                return json.dumps({'workflow_runs': [dict(runs, name='build', head_branch='main',
                                                          updated_at='2026-11-23T10:00:00Z')]})
            if 'review-requested' in url:
                return json.dumps({'total_count': 5, 'items': [{'title': 'Fix ğ', 'number': 7,
                                   'repository_url': 'https://api.github.com/repos/x/lib'}]})
            if 'author' in url:
                return json.dumps({'total_count': 1, 'items': []})
            raise HTTPError(url, 404, 'nf', {}, None)
        notes = []
        feed = d.GitHubFeed(self.settings, lambda *a: notes.append(a), fetch=fetch)
        feed.refresh(NOW)
        s = feed.snapshot(NOW + 30)
        self.assertEqual([c['repo'] for c in s['ci']], ['esp-ui'])
        self.assertEqual(s['ci'][0]['state'], 'ok')
        self.assertEqual(s['prs']['review'], 5)
        self.assertEqual(s['prs']['items'][0], {'repo': 'lib', 'title': 'Fix g', 'number': 7, 'review': True})
        self.assertEqual(s['age'], 30)
        self.assertEqual(s['error'], '')
        self.assertEqual(notes, [])  # first sight of a run never notifies
        runs.update(conclusion='failure', id=2)
        feed.refresh(NOW + 600)
        feed.refresh(NOW + 1200)  # same failed run again: one card only
        self.assertEqual(len(notes), 1)
        self.assertEqual(notes[0][2], 'esp-ui: CI failed')

    def test_error_keeps_last_good_data(self):
        self.settings.update({'github': {'user': 'kaan', 'repos': ['kaan/esp-ui']}})
        fail = {'on': False}
        def fetch(url, token='', accept=''):
            if fail['on']:
                raise HTTPError(url, 403, 'rate', {}, None)
            if 'contributions' in url:
                return HTML
            if '/actions/runs' in url:
                return json.dumps({'workflow_runs': [{'status': 'completed', 'conclusion': 'success', 'id': 1,
                                                      'name': 'CI', 'updated_at': '2026-11-23T10:00:00Z'}]})
            return json.dumps({'total_count': 2, 'items': []})
        feed = d.GitHubFeed(self.settings, fetch=fetch)
        feed.refresh(NOW)
        fail['on'] = True
        feed.refresh(NOW + 600)
        s = feed.snapshot(NOW + 600)
        self.assertEqual(s['error'], 'rate limited')
        self.assertEqual([c['state'] for c in s['ci']], ['ok'])
        self.assertEqual(s['prs']['review'], 2)
        self.assertEqual(s['contrib'], '1042')
        self.assertEqual(s['age'], 600)  # age keeps growing while polls fail
        fail['on'] = False
        feed.refresh(NOW + 1200)
        self.assertEqual(feed.snapshot(NOW + 1200)['age'], 0)

    def test_unconfigured_and_run_states(self):
        feed = d.GitHubFeed(self.settings, fetch=lambda *a, **k: self.fail('no fetch when unconfigured'))
        feed.refresh(NOW)
        self.assertEqual(feed.snapshot(), {'configured': False})
        self.assertEqual(d.run_state({'status': 'in_progress'}), 'running')
        self.assertEqual(d.run_state({'status': 'queued'}), 'queued')
        self.assertEqual(d.run_state({'status': 'completed', 'conclusion': 'timed_out'}), 'fail')


if __name__ == '__main__':
    unittest.main()
