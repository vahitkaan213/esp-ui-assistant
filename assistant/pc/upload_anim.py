#!/usr/bin/env python3
"""Upload a packed character loop (pack_anim.py) to the ESP SD card as /assistant/anim.mjp (firmware v1.4+).
Usage: upload_anim.py anim.mjp      (ESP UI the ESP UI board only, via esplink)"""
import sys, time
from esplink import EspLink
data = open(sys.argv[1], 'rb').read()
link = EspLink(on_event=lambda e: None)
link.connected.wait(15); time.sleep(1.0)
t = time.time(); link.upload('anim.mjp', data)
print(f'uploaded anim.mjp {len(data) / 1e6:.2f} MB in {time.time() - t:.0f}s (CRC ok)', flush=True)
link.cmd('P'); time.sleep(2)
