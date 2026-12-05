"""ESP UI v2.7 (Kaan 2026-11-26: "Wi-Fi ile de çalışacak hale getir"): HID keys over Wi-Fi.

When the ESP is not plugged into the PC by USB, its keyboard / deck / Claude keys arrive
as {"type": "hid", "mods": m, "key": usage, "consumer": code} actions and are typed here
through a virtual uinput keyboard (python-evdev; /dev/uinput is writable by the session
user). The codes are the same USB HID values the firmware sends over USB, so one table
on the ESP serves both paths.
"""
import threading
import time

try:
    from evdev import UInput, ecodes as e
except ImportError:  # bridge still runs; HID over Wi-Fi reports the reason
    UInput = None

_KEYS = {0x28: 'ENTER', 0x29: 'ESC', 0x2A: 'BACKSPACE', 0x2B: 'TAB', 0x2C: 'SPACE', 0x2D: 'MINUS',
         0x2E: 'EQUAL', 0x2F: 'LEFTBRACE', 0x30: 'RIGHTBRACE', 0x31: 'BACKSLASH', 0x33: 'SEMICOLON',
         0x34: 'APOSTROPHE', 0x35: 'GRAVE', 0x36: 'COMMA', 0x37: 'DOT', 0x38: 'SLASH', 0x39: 'CAPSLOCK',
         0x46: 'SYSRQ', 0x49: 'INSERT', 0x4A: 'HOME', 0x4B: 'PAGEUP', 0x4C: 'DELETE', 0x4D: 'END',
         0x4E: 'PAGEDOWN', 0x4F: 'RIGHT', 0x50: 'LEFT', 0x51: 'DOWN', 0x52: 'UP'}
_KEYS.update({0x04 + i: chr(ord('A') + i) for i in range(26)})
_KEYS.update({0x1E + i: str((i + 1) % 10) for i in range(10)})
_KEYS.update({0x3A + i: f'F{i + 1}' for i in range(12)})
_CONSUMER = {0xCD: 'PLAYPAUSE', 0xB5: 'NEXTSONG', 0xB6: 'PREVIOUSSONG', 0xE2: 'MUTE',
             0xE9: 'VOLUMEUP', 0xEA: 'VOLUMEDOWN'}
_MODS = ('LEFTCTRL', 'LEFTSHIFT', 'LEFTALT', 'LEFTMETA', 'RIGHTCTRL', 'RIGHTSHIFT', 'RIGHTALT', 'RIGHTMETA')

_lock = threading.Lock()
_device = None


def _code(name):
    return getattr(e, 'KEY_' + name)


def _open():
    global _device
    if _device is None:
        if UInput is None:
            raise RuntimeError('python-evdev yok; Wi-Fi tuşları çalışmaz.')
        codes = {_code(n) for n in list(_KEYS.values()) + list(_CONSUMER.values()) + list(_MODS)}
        _device = UInput({e.EV_KEY: sorted(codes)}, name='ESP UI Wi-Fi keyboard')
        time.sleep(0.3)  # let the compositor pick up the new device before the first key
    return _device


def tap(mods=0, key=0, consumer=0):
    """Press modifiers + one key (or one media key), then release everything."""
    mods, key, consumer = int(mods) & 0xFF, int(key), int(consumer)
    names = [_MODS[bit] for bit in range(8) if mods >> bit & 1]
    target = _CONSUMER.get(consumer) if consumer else _KEYS.get(key)
    if not target and not names:
        raise ValueError('Bilinmeyen tuş.')
    with _lock:
        ui = _open()
        held = [_code(n) for n in names] + ([_code(target)] if target else [])
        for code in held:
            ui.write(e.EV_KEY, code, 1)
            ui.syn()
            time.sleep(0.008)
        for code in reversed(held):
            ui.write(e.EV_KEY, code, 0)
            ui.syn()
        time.sleep(0.004)
