"""mk68.py HUNKFILE OUT - OUT.rsrc, a 68k Mac program of one CODE segment, from an Amiga hunk file without relocations"""
import struct,sys
b=open(sys.argv[1],'rb').read(); w=lambda o: struct.unpack('>I',b[o:o+4])[0]
o=8
assert w(0)==0x3F3; n=w(8); o=20+4*n; code=None
while o<len(b):
    t=w(o)&0x3FFFFFFF
    if t in(0x3E9,0x3EA): l=w(o+4)*4; code=code or b[o+8:o+8+l]; o+=8+l
    elif t==0x3EB: o+=8
    elif t==0x3F2: o+=4
    elif t==0x3F0:
        o+=4
        while w(o): o+=8+4*w(o)
        o+=4
    elif t==0x3EC: raise SystemExit('relocations')
    else: raise SystemExit(hex(t))
res={('CODE',0):struct.pack('>IIII',40,1024,8,32)+struct.pack('>HHHH',0,0x3F3C,1,0xA9F0),('CODE',1):struct.pack('>HH',0,1)+code,('SIZE',-1):struct.pack('>HII',0x5880,2000000,2000000)}
data=b'';ent={}
for (t,i),d in res.items(): ent.setdefault(t,[]).append((i,len(data))); data+=struct.pack('>I',len(d))+d
tl=struct.pack('>H',len(ent)-1);refs=b'';base=2+8*len(ent)
for t,v in ent.items():
    tl+=t.encode()+struct.pack('>HH',len(v)-1,base+len(refs))
    for i,off in v: refs+=struct.pack('>hHI I'.replace(' ',''),i,0xFFFF,off,0)
m=tl+refs; mp=struct.pack('>IIII',256,256+len(data),len(data),28+len(m))+bytes(8)+struct.pack('>HH',28,28+len(m))+m
open(sys.argv[2]+'.rsrc','wb').write(struct.pack('>IIII',256,256+len(data),len(data),len(mp))+bytes(240)+data+mp); open(sys.argv[2],'wb').write(b'')
print(len(code),'bytes of code')
