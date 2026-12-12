"""Finds sprites that appear or vanish inside the widened strips, from bhb --wide --log-sprites:
sprites (the game's and the strip sprites) that appear with their left edge at screen X 320-359
or vanish with their right edge at -39..0, with no sprite within 24 pixels on the neighbouring
frame. Usage: popin.py LOG"""
import sys, collections
def entry(e):
    y=((e[0]<<8|e[1])&0x3FF)-128; sz=e[2]; attr=e[4]<<8|e[5]; x=((e[6]<<8|e[7])&0x1FF)-128
    return (x,y,(((sz>>2)&3)+1)*8,((sz&3)+1)*8,attr&0x7FF)
def frames(path):
    d=open(path,'rb').read()
    for f in range(len(d)//1280):
        sat=d[f*1280:f*1280+640]; ex=d[f*1280+640:(f+1)*1280]; out=[]; i=0; seen=set()
        while i not in seen and i<80:
            seen.add(i); e=sat[i*8:i*8+8]; out.append(entry(e))
            if e[3]&0x7F==0: break
            i=e[3]&0x7F
        for k in range(80):
            e=ex[k*8:k*8+8]
            if not any(e): break
            out.append(entry(e))
        yield f+1,out
def near(s,lst):
    return any(abs(t[0]-s[0])<=24 and abs(t[1]-s[1])<=24 for t in lst)
ev=collections.Counter(); ex={}
prev=[]
for f,cur in frames(sys.argv[1]):
    vis=lambda s: -40 < s[0]+s[2] and s[0] < 360 and s[1]+s[3] > 0 and s[1] < 200 and s[0] > -127
    for s in cur:
        if vis(s) and 320 <= s[0] < 360 and not near(s,prev):
            k=('in',s[4]); ev[k]+=1; ex.setdefault(k,(f,s))
    for s in prev:
        if vis(s) and -40 < s[0]+s[2] <= 0 and not near(s,cur):
            k=('out',s[4]); ev[k]+=1; ex.setdefault(k,(f,s))
    prev=cur
print('events', sum(ev.values()))
for k,n in ev.most_common(8):
    print(k[0],'tile %03X'%k[1],n,'first frame %d at'%ex[k][0],ex[k][1][:4])
