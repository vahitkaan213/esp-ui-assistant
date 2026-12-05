import importlib.util
import json
from pathlib import Path
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
import io
from urllib.request import Request, urlopen
from urllib.error import HTTPError

spec = importlib.util.spec_from_file_location('dashboard_server', Path(__file__).with_name('server.py'))
server = importlib.util.module_from_spec(spec)
spec.loader.exec_module(server)


class DashboardTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.path = Path(self.temp.name) / 'state.json'
        self.store = server.Store(self.path)

    def tearDown(self):
        self.temp.cleanup()

    def test_weather_update_validation_and_stale_timeout(self):
        current={'current': {'temperature_2m': -3.4, 'weather_code': 71, 'is_day': 0}}
        before=self.store.snapshot()['rev']
        with patch.object(server, 'urlopen', return_value=io.StringIO(json.dumps(current))):
            server.refresh_weather(self.store)
        state=self.store.snapshot()
        self.assertTrue(state['weather']['valid'])
        self.assertEqual(state['weather']['temperature'], -3)
        self.assertFalse(state['weather']['day'])
        self.assertGreater(state['rev'], before)
        previous=dict(self.store.weather)
        current['current']['temperature_2m']=float('nan')
        with patch.object(server, 'urlopen', return_value=io.StringIO(json.dumps(current))):
            with self.assertRaises(ValueError):server.refresh_weather(self.store)
        self.assertEqual(self.store.weather,previous)
        self.store.weather['updated']=time.time()-1801
        self.assertFalse(self.store.snapshot()['weather']['valid'])

    def test_media_commands_route_to_mpris(self):
        self.store.media['service']='org.mpris.MediaPlayer2.test'
        hub=server.Hub(('127.0.0.1',0),self.store,{'token':'test-token','pair_code':'123456'})
        threading.Thread(target=hub.serve_forever,daemon=True).start()
        try:
            for action,method in [('media_previous','Previous'),('media_toggle','PlayPause'),('media_next','Next')]:
                req=Request('http://127.0.0.1:'+str(hub.server_port)+'/api/action',
                    data=json.dumps({'type':action}).encode(),
                    headers={'Content-Type':'application/json','Authorization':'Bearer test-token'})
                with patch.object(server,'call') as call_mock:
                    with urlopen(req) as response:self.assertEqual(response.status,200)
                    call_mock.assert_called_once_with('org.mpris.MediaPlayer2.test','/org/mpris/MediaPlayer2',
                        'org.mpris.MediaPlayer2.Player',method)
        finally:
            hub.shutdown();hub.server_close()

    def test_task_retry_is_idempotent_and_persistent(self):
        add = {'type': 'task_add', 'title': 'Türkçe: çalışma', 'event_id': 'one'}
        self.store.action(add)
        self.store.action(add)
        task = self.store.snapshot()['tasks'][0]
        self.assertEqual(task['label'], 'Turkce: calisma')
        self.store.action({'type': 'task_toggle', 'id': task['id'], 'done': True, 'event_id': 'two'})
        self.store.action({'type': 'task_toggle', 'id': task['id'], 'done': True, 'event_id': 'two'})
        restored = server.Store(self.path)
        self.assertEqual(len(restored.data['tasks']), 1)
        self.assertTrue(restored.data['tasks'][0]['done'])

    def test_notification_dismiss_does_not_reappear_on_poll(self):
        self.assertTrue(self.store.notify('phone:1', 'App', 'Title', 'Body'))
        ident = self.store.data['notifications'][0]['id']
        self.store.action({'type': 'notification_dismiss', 'id': ident})
        self.assertFalse(self.store.notify('phone:1', 'App', 'Title', 'Body'))
        self.assertEqual(self.store.snapshot()['notifications'], [])
        self.assertTrue(self.store.notify('phone:1', 'App', 'Title', 'Changed'))
        self.assertEqual(self.store.data['seq'], 2)

    def test_pomodoro_expiry_advances_once_and_survives_restart(self):
        self.store.action({'type': 'pomo_set', 'remaining': 1, 'running': True, 'focus': 25, 'rest': 5})
        self.store.data['pomo']['ends_at'] = time.time() - 1
        first = self.store.snapshot()['pomo']
        second = self.store.snapshot()['pomo']
        self.assertEqual(first['mode'], 'rest')
        self.assertFalse(first['running'])
        self.assertEqual(first['remaining'], 300)
        self.assertEqual(first['version'], second['version'])
        self.assertEqual(server.Store(self.path).snapshot()['pomo']['mode'], 'rest')

    def test_esp_page_command_over_serial(self):
        import os, pty
        master, slave = pty.openpty()
        seen = []
        def fake_esp():
            data = b''
            while not data.endswith(b'\n'):
                data += os.read(master, 64)
            seen.append(data)
            name = data[1:-1].decode()
            os.write(master, b'LYRICS BRIDGE lines=0\nPAGE %s\n' % (b'clock' if name == '?' else name.encode()))
        for wanted, expected in ((None, 'clock'), ('deck', 'deck')):
            worker = threading.Thread(target=fake_esp); worker.start()
            self.assertEqual(server.esp_serial.page(wanted, port=os.ttyname(slave)), expected)
            worker.join(2)
        self.assertEqual(seen, [b'g?\n', b'gdeck\n'])
        with self.assertRaises(server.esp_serial.UploadError):
            server.esp_serial.page('nope', port=os.ttyname(slave))
        os.close(master); os.close(slave)

    def test_task_limit(self):
        for i in range(20):
            self.store.action({'type': 'task_add', 'title': str(i)})
        with self.assertRaises(ValueError):
            self.store.action({'type': 'task_add', 'title': 'Too many'})
        self.assertEqual(len(self.store.data['tasks']), 20)

    def test_http_auth_pairing_and_device_status(self):
        hub = server.Hub(('127.0.0.1', 0), self.store, {'token': 'test-token', 'pair_code': '123456'})
        thread = threading.Thread(target=hub.serve_forever, daemon=True)
        thread.start()
        base = 'http://127.0.0.1:' + str(hub.server_port)
        try:
            with self.assertRaises(HTTPError) as error:
                urlopen(base + '/api/state')
            self.assertEqual(error.exception.code, 401)
            error.exception.close()
            req = Request(base + '/api/pair', data=json.dumps({'code': '000000'}).encode(), headers={'Content-Type':'application/json'})
            with self.assertRaises(HTTPError) as error:
                urlopen(req)
            self.assertEqual(error.exception.code, 403)
            error.exception.close()
            req = Request(base + '/api/pair', data=json.dumps({'code': '123456'}).encode(), headers={'Content-Type':'application/json'})
            self.assertEqual(json.load(urlopen(req))['token'], 'test-token')
            req = Request(base + '/api/state', headers={'Authorization':'Bearer test-token', 'X-ESP-Device':'JC4827W543'})
            self.assertTrue(json.load(urlopen(req))['device_connected'])
        finally:
            hub.shutdown()
            hub.server_close()


if __name__ == '__main__':
    unittest.main()
