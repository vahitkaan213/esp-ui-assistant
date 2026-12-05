"""Validate the ESP's keyboard while exclusively grabbing ONLY its input device.

No test keystrokes reach the desktop. Requires pyserial and local input access.
Run from the project root; optional first argument selects the CDC serial port.
"""
import fcntl
import os
from pathlib import Path
import select
import serial
import struct
import sys
import time

EVIOCGRAB = 0x40044590
EVENT = struct.Struct('llHHi')


# DECK tiles -> expected Linux key codes (pressed in this order, then released).
DECK_EXPECT = [
    ('PREV', [165]), ('PLAY', [164]), ('NEXT', [163]), ('MUTE', [113]),
    ('VOL -', [114]), ('VOL +', [115]), ('MIC', [125, 113]), ('SHOT', [99]),
    ('DESKTOP', [125, 32]), ('WINDOWS', [125, 17]), ('TERMINAL', [29, 56, 20]), ('LOCK', [125, 38]),
]


def find_keyboards():
    # Grab every input device of the ESP (keyboard and consumer control may be
    # split by the kernel) so no test key ever reaches the desktop.
    found = []
    for device in Path('/sys/class/input').glob('event*/device'):
        name = (device / 'name').read_text().strip()
        vendor = (device / 'id/vendor').read_text().strip()
        if 'ESP UI Touch Keyboard' in name and vendor == '303a':
            found.append(Path('/dev/input') / device.parent.name)
    if not found:
        raise RuntimeError('ESP UI HID keyboard not enumerated')
    return found


def main():
    paths = find_keyboards()
    fds = [os.open(path, os.O_RDONLY | os.O_NONBLOCK) for path in paths]
    link = None
    grabbed = []
    try:
        # Abort if exclusive capture fails; never type test keys into an app.
        for fd in fds:
            fcntl.ioctl(fd, EVIOCGRAB, 1)
            grabbed.append(fd)
        path = ', '.join(map(str, paths))
        link = serial.Serial(sys.argv[1] if len(sys.argv) > 1 else '/dev/ttyACM1', 115200, timeout=.2)

        def reply(key, prefix, timeout=10):
            link.write(key)
            until = time.monotonic() + timeout
            while time.monotonic() < until:
                line = link.readline().decode(errors='replace').strip()
                if line.startswith(prefix):
                    return line
            raise RuntimeError('No serial reply to ' + repr(key))

        def key_events(seconds):
            result = []
            until = time.monotonic() + seconds
            while time.monotonic() < until:
                ready, _, _ = select.select(fds, [], [], max(0, until - time.monotonic()))
                for fd in ready:
                    raw = os.read(fd, EVENT.size * 64)
                    for _, _, kind, code, value in EVENT.iter_unpack(raw):
                        if kind == 1:
                            result.append((code, value))
            return result

        print('Exclusively captured:', path)
        print(reply(b'I', 'DASHBOARD '))
        for key, prefix in [(b'E', 'KEYBOARD_SELFTEST '), (b'T', 'BOOT_SELFTEST '), (b'G', 'TIMER_TOUCH_SELFTEST ')]:
            result = reply(key, prefix)
            assert result.endswith(' PASS'), result
            print(result)
        link.write(b'C')
        time.sleep(.1)
        for page in ['slideshow', 'dashboard', 'nowplaying', 'lyricart', 'deck', 'info', 'brightness', 'wallpaper', 'keyboard', 'clock']:
            result = reply(b'B', 'PAGE ')
            assert result == 'PAGE ' + page, result
            print(result)
        for page in ['slideshow', 'dashboard', 'nowplaying', 'lyricart', 'deck', 'info', 'brightness', 'wallpaper', 'keyboard']:
            assert reply(b'B', 'PAGE ') == 'PAGE ' + page
        assert 'usb_hid=1' in reply(b'I', 'DASHBOARD ')

        count = int(reply(b'S', 'FRAME_RGB565 ').split()[1])
        raw = b''
        until = time.monotonic() + 6
        while len(raw) < count and time.monotonic() < until:
            raw += link.read(count - len(raw))
        assert len(raw) == 480 * 272 * 2, len(raw)
        root = Path(__file__).resolve().parent.parent
        (root / 'preview/usb-keyboard-device.rgb565').write_bytes(raw)
        key_events(.05)
        link.write(b'V')  # q through the same press/release handler as touch.
        events = key_events(.5)
        assert (16, 1) in events and (16, 0) in events, events
        assert events.index((16, 1)) < events.index((16, 0)), events
        print('Linux received KEY_Q down/up:', events)
        link.write(b'C')
        time.sleep(.1)
        key_events(.05)
        link.write(b'V')  # Must be ignored on the clock page.
        assert key_events(.25) == [], 'Clock page emitted keyboard input'
        print('Clock page emits no test keys (PASS)')
        link.write(b'K0')  # DECK button outside the deck page: must be ignored.
        assert key_events(.3) == [], 'DECK key sent outside the deck page'
        link.write(b'O')  # open the DECK page
        time.sleep(.3)
        key_events(.05)
        for slot, (label, codes) in zip('0123456789ab', DECK_EXPECT):
            link.write(b'K' + slot.encode())
            events = key_events(.35)
            downs = [code for code, value in events if value == 1]
            ups = [code for code, value in events if value == 0]
            assert downs == codes and sorted(ups) == sorted(codes), (label, events)
            print(f'DECK {label}: {downs} (PASS)')
        print(reply(b'I', 'DASHBOARD '))
    finally:
        if link is not None:
            link.write(b'C')
            time.sleep(.1)
            link.close()
        for fd in grabbed:
            fcntl.ioctl(fd, EVIOCGRAB, 0)
        for fd in fds:
            os.close(fd)


if __name__ == '__main__':
    main()
