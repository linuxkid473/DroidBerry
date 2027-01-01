#!/usr/bin/env python3
"""xref.py ELF 0xSTRING_OR_DATA_ADDR... : Thumb/ARM code that forms this pc-relative address (ldr rX,[pc] + add rX,pc).
xref.py ELF -b 0xFUNC [N] : Thumb bl/blx calls to FUNC, with the N halfword offsets before them as immediates (mov/movs)."""
import struct,sys
d=open(sys.argv[1],'rb').read(); u=lambda o:struct.unpack_from('<I',d,o)[0]; h=lambda o:struct.unpack_from('<H',d,o)[0]
pho=u(28); n=h(44); seg=[p for p in (struct.unpack_from('<8I',d,pho+32*i) for i in range(n)) if p[0]==1 and p[6]&1]
if sys.argv[2]=='-b':
    f=int(sys.argv[3],16)&~1; back=int(sys.argv[4]) if len(sys.argv)>4 else 24
    for t,o,v,_,fs,ms,fl,al in seg:
        for i in range(o,o+fs-3,2):
            a,b=h(i),h(i+2)
            if a&0xf800!=0xf000 or not (b&0xc000==0xc000 or b&0xd000==0x9000): continue
            s=a>>10&1; j1=b>>13&1; j2=b>>11&1; i1=1-(j1^s); i2=1-(j2^s); x=(b>>12&1)
            off=(s<<24|i1<<23|i2<<22|(a&0x3ff)<<12|(b&0x7ff)<<1); off-=(1<<25) if s else 0; pc=i-o+v+4
            if not x: pc&=~3   # blx
            if (pc+off)&~1!=f: continue
            im=[]
            for k in range(i-back*2,i,2):
                w=h(k)
                if w&0xf800==0x2000: im.append(f'r{w>>8&7}={w&255}')
            print(hex(i-o+v),' '.join(im[-7:]))
else:
    T={int(x,16) for x in sys.argv[2:]}
    for t,o,v,_,fs,ms,fl,al in seg:
        lit={}
        for i in range(o,o+fs-1,2):
            w=h(i); a=i-o+v
            if w&0xf800==0x4800: lit[w>>8&7]=(((a+4)&~3)+(w&255)*4,a)
            elif w==0xf8df and i+3<o+fs: x=h(i+2); lit[x>>12]=(((a+4)&~3)+(x&0xfff),a)
            elif w&0xff78==0x4478:
                r=(w&7)|(w>>4&8)
                if r in lit and a-lit[r][1]<0x60 and lit[r][0]-v+o+4<=len(d) and (u(lit[r][0]-v+o)+a+4)&0xffffffff in T: print(hex(a),'r%d'%r,hex((u(lit[r][0]-v+o)+a+4)&0xffffffff))
