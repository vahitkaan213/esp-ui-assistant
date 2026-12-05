import sys,glob,os,struct
from PIL import Image, ImageDraw
files=sorted(glob.glob('out/*.rgb565')); imgs=[]
for f in files:
    raw=open(f,'rb').read(); px=struct.unpack('<%dH'%(len(raw)//2),raw)
    im=Image.new('RGB',(480,272)); im.putdata([(((p>>11)&31)*255//31,((p>>5)&63)*255//63,(p&31)*255//31) for p in px])
    big=im.resize((960,544),Image.NEAREST); big.save(f[:-7]+'.png'); imgs.append((os.path.basename(f)[:-7],im))
cols=2; W,H=480,272; pad=24
sheet=Image.new('RGB',(cols*(W+pad)+pad,((len(imgs)+1)//2)*(H+pad+18)+pad),(30,30,30)); d=ImageDraw.Draw(sheet)
for i,(n,im) in enumerate(imgs):
    x=pad+(i%cols)*(W+pad); y=pad+(i//cols)*(H+pad+18)
    d.text((x,y),n,fill=(200,200,200)); sheet.paste(im,(x,y+16))
sheet.save('out/sheet.png'); print(sheet.size)
