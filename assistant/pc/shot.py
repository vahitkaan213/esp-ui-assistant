"""Save an ESP screenshot as PNG (portrait, as the user sees it). Usage: shot.py out.png [rotation]"""
import sys, time, numpy as np
from PIL import Image
from esplink import EspLink
events=[]
link=EspLink(on_event=events.append); link.connected.wait(10); time.sleep(0.3)
for cmd in sys.argv[3:]:
    link.cmd(cmd[0], cmd[1:]); time.sleep(0.15)
time.sleep(0.4)
raw=link.screenshot()
a=np.frombuffer(raw,dtype='<u2').reshape(272,480)
rgb=np.stack([((a>>11)&31)<<3,((a>>5)&63)<<2,(a&31)<<3],-1).astype(np.uint8)
img=Image.fromarray(rgb)
rot=int(sys.argv[2]) if len(sys.argv)>2 else 1
img=img.transpose(Image.ROTATE_90 if rot==1 else Image.ROTATE_270)
img.save(sys.argv[1]); print('saved', img.size, 'events', events[-5:])
