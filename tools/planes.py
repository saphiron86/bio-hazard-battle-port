"""Draws plane A and plane B of a bhb --dump-vdp file side by side (PNG), with the 320-pixel view
and the widened 400-pixel one marked. Usage: planes.py DUMP OUT.png"""
import sys
from PIL import Image, ImageDraw
d=open(sys.argv[1],'rb').read(); r=d[:32]; vram=d[32:32+65536]
cram=[d[32+65536+i*2] | d[32+65536+i*2+1]<<8 for i in range(64)]
pal=[(((c>>1)&7)*36,((c>>5)&7)*36,((c>>9)&7)*36) for c in cram]
W={0:32,1:64,3:128}[r[16]&3]; H={0:32,1:64,3:128}[(r[16]>>4)&3]
def plane(base):
    img=Image.new('RGB',(W*8,H*8))
    px=img.load()
    for cy in range(H):
        for cx in range(W):
            e=vram[(base+(cy*W+cx)*2)&0xFFFF]<<8|vram[(base+(cy*W+cx)*2+1)&0xFFFF]
            t=e&0x7FF; p=(e>>13)&3; hf=e>>11&1; vf=e>>12&1
            for y in range(8):
                for x in range(8):
                    sx=7-x if hf else x; sy=7-y if vf else y
                    b=vram[(t*32+sy*4+sx//2)&0xFFFF]; c=(b>>4) if sx%2==0 else b&15
                    if c: px[cx*8+x,cy*8+y]=pal[p*16+c]
    return img
a=plane((r[2]&0x38)<<10); b=plane((r[4]&7)<<13)
hs=(r[13]&0x3f)<<10
ha=(vram[hs]<<8|vram[hs+1])&0x3ff; hb=(vram[hs+2]<<8|vram[hs+3])&0x3ff
vsa=(d[32+65536+128]|d[32+65536+129]<<8)&0x3ff; vsb=(d[32+65536+130]|d[32+65536+131]<<8)&0x3ff
out=Image.new('RGB',(W*16+8,H*8),(40,0,40)); out.paste(a,(0,0)); out.paste(b,(W*8+8,0))
dr=ImageDraw.Draw(out)
for off,h,vs in ((0,ha,vsa),(W*8+8,hb,vsb)):
    x0=(-h)%(W*8)
    for x,col in ((x0,(0,255,0)),((x0-40)%(W*8),(255,0,0))):
        dr.line([(off+x,vs%(H*8)),(off+x,vs%(H*8)+223)],fill=col)
    for x,col in (((x0+320)%(W*8),(0,255,0)),((x0+360)%(W*8),(255,0,0))):
        dr.line([(off+x,vs%(H*8)),(off+x,vs%(H*8)+223)],fill=col)
print('hsA %d hsB %d vsA %d vsB %d'%(ha,hb,vsa,vsb))
out.save(sys.argv[2])
