#!/usr/bin/env python3
"""dis.py ELF symbol|0xaddr [bytes]: disassemble part of a sectionless QNX ELF, naming PLT targets and symbols."""
import struct,sys,subprocess,glob,tempfile,os,re
f=sys.argv[1]; d=open(f,'rb').read(); u=lambda o:struct.unpack_from('<I',d,o)[0]
pho=u(28); n=struct.unpack_from('<H',d,44)[0]; ph=[struct.unpack_from('<8I',d,pho+32*i) for i in range(n)]
def off(v):
    for p in ph:
        if p[0]==1 and p[2]<=v<p[2]+p[4]: return v-p[2]+p[1]
dyn={}
for p in ph:
    if p[0]==2:
        for i in range(0,p[4],8):
            t,v=struct.unpack_from('<iI',d,p[1]+i)
            if t==0: break
            dyn.setdefault(t,v)
sy,st=off(dyn[6]),off(dyn[5]); cnt=(dyn[5]-dyn[6])//16; syms={}; addr={}; name=[]
for i in range(cnt):
    a,v,z,inf,o,sh=struct.unpack_from('<IIIBBH',d,sy+16*i); e=d.index(b'\0',st+a); s=d[st+a:e].decode('latin1'); name.append(s)
    if sh and v: syms[s]=(v,z); addr.setdefault(v&~1,s)
got={}
for i in range(0,dyn.get(2,0),8):
    r,inf=struct.unpack_from('<II',d,off(dyn[23])+i); got[r]=name[inf>>8]
plt={}
for p in ph:                       # PLT entry: add ip,pc,#a / add ip,ip,#b / ldr pc,[ip,#c]!
    if p[0]==1 and p[6]&1:
        for o in range(p[1],p[1]+p[4]-12,4):
            a,b,c=struct.unpack_from('<III',d,o)
            if a>>12==0xe28fc and b>>12==0xe28cc and c>>12==0xe5bcf:
                im=lambda x:((x&255)>>(2*(x>>8&15))|(x&255)<<(32-2*(x>>8&15)))&0xffffffff if x>>8&15 else x&255
                v=o-p[1]+p[2]; t=v+8+im(a&0xfff)+im(b&0xfff)+(c&0xfff)
                if t in got: plt[v]=got[t]
s=sys.argv[2]; v,z=(int(s,16),0x100) if s.startswith('0x') else syms[s]
z=int(sys.argv[3],0) if len(sys.argv)>3 else z or 0x80; thumb=v&1; v&=~1; o=off(v); b=glob.glob('/opt/homebrew/share/android-commandlinetools/ndk/28*/toolchains/llvm/prebuilt/darwin-x86_64/bin')[0]
with tempfile.TemporaryDirectory() as t:
    open(t+'/a','wb').write(d[o:o+z]); subprocess.check_call([b+'/llvm-objcopy','-I','binary','-O','elf32-littlearm','--rename-section=.data=.text,code',t+'/a',t+'/b'])
    x=subprocess.run([b+'/llvm-objdump','-d','--no-show-raw-insn','--triple='+('thumbv7a' if thumb else 'armv7a'),'--mattr=+neon,+vfp3','--adjust-vma='+hex(v),t+'/b'],capture_output=True,text=True).stdout
def nm(m):
    a=int(m.group(1),16); return m.group(1)+(' <%s>'%(plt.get(a) or addr.get(a)) if a in plt or a in addr else '')
rel=lambda m:hex(int(m.group(0),16)+v & 0xffffffff)
for l in x.splitlines()[6:]:
    l=re.sub(r'^\s*([0-9a-f]+):',lambda m:'%8x:'%(int(m.group(1),16)+v),l)
    if re.search(r'\t(b|bl|blx|cbz|cbnz|b[a-z]{2}|bl[a-z]{2}|b[a-z.]+)\t|@ 0x',l): l=re.sub(r'0x[0-9a-f]+(?=$| @ imm| +<)',rel,l,count=1) if '@ 0x' not in l else re.sub(r'(?<=@ )0x[0-9a-f]+',rel,l)
    l=re.sub(r'\s*@ imm = .*','',re.sub(r' <[^>]*>','',l)); m=re.match(r'\s*([0-9a-f]+):',l)
    if m and int(m.group(1),16) in addr: print('<%s>'%addr[int(m.group(1),16)])
    print(re.sub(r'(0x[0-9a-f]+)$',nm,l))
