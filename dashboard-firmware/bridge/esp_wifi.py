"""ESP UI v2.7: page and wallpaper commands over Wi-Fi when the USB serial port is absent.

The ESP serves them on port 80 (same server as /battery). Requests carry the bridge's
bearer token, which the firmware also has (bridge_config.h), so nobody else on the LAN
can switch pages or write to the SD card. The ESP address is the one its /api/state
polls come from.
"""
import json
import secrets
import zlib
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen

from esp_serial import MAX_BYTES, NAME_RE, PAGES, UploadError


def _call(host, token, path, data=None, content_type=None, timeout=5):
    if not host:
        raise UploadError('ESP ne USB ile ne de Wi-Fi ile bağlı.')
    headers = {'Authorization': 'Bearer ' + token}
    if content_type:
        headers['Content-Type'] = content_type
    try:
        with urlopen(Request(f'http://{host}{path}', data=data, headers=headers,
                             method='POST' if data is not None else 'GET'), timeout=timeout) as response:
            return json.load(response)
    except HTTPError as error:
        try:
            reason = json.load(error).get('error', str(error.code))
        except ValueError:
            reason = str(error.code)
        raise UploadError('ESP reddetti: ' + reason) from None
    except (URLError, OSError, ValueError) as error:
        raise UploadError(f'ESP Wi-Fi bağlantısı yok ({error}).') from None


def page(host, token, name=None):
    if name is not None and name not in PAGES:
        raise UploadError('Bilinmeyen sayfa.')
    result = _call(host, token, '/page' + (f'?name={name}' if name else ''), data=b'' if name else None)
    if result.get('page') not in PAGES:
        raise UploadError('ESP sayfayı açamadı.')
    return result['page']


def send_wallpaper(host, token, name, data):
    """Same contract as esp_serial.send_wallpaper: (index, total, load_ms or existing name)."""
    if not NAME_RE.match(name):
        raise UploadError('Dosya adı geçersiz.')
    if not 64 <= len(data) <= MAX_BYTES or data[:3] != b'\xff\xd8\xff':
        raise UploadError('Geçerli bir JPEG değil veya 1 MB sınırını aşıyor.')
    boundary = 'esp' + secrets.token_hex(12)
    body = (f'--{boundary}\r\nContent-Disposition: form-data; name="file"; filename="{name}"\r\n'
            'Content-Type: image/jpeg\r\n\r\n').encode() + data + f'\r\n--{boundary}--\r\n'.encode()
    path = f'/wallpaper?name={name}&size={len(data)}&crc={zlib.crc32(data):08x}'
    result = _call(host, token, path, data=body, content_type='multipart/form-data; boundary=' + boundary, timeout=60)
    if result.get('duplicate'):
        return int(result['index']), int(result['total']), str(result['name'])
    return int(result['index']), int(result['total']), int(result['load_ms'])
