#!/usr/bin/env python3
"""fun.py ELF NAME|0xADDR[:BYTES] ... | fun.py ELF -c IMPORT [ctx]
Disassembles functions of a QNX ELF (ARM or Thumb) with calls, literals and strings resolved. -c shows every call site of a symbol."""
import struct,sys,subprocess,glob,tempfile,re,os
OD=glob.glob('/opt/homebrew/share/android-commandlinetools/ndk/28*/toolchains/llvm/prebuilt/*/bin/llvm-objdump')[0]; OC=OD.replace('objdump','objcopy')
class Elf:
    def __init__(s,f):
        s.d=d=open(f,'rb').read(); u=lambda o:struct.unpack_from('<I',d,o)[0]; pho=u(28); n=struct.unpack_from('<H',d,44)[0]
        s.ph=[struct.unpack_from('<8I',d,pho+32*i) for i in range(n)]; dy={}
        for p in s.ph:
            if p[0]==2:
                for i in range(0,p[4],8):
                    t,v=struct.unpack_from('<iI',d,p[1]+i)
                    if t==0: break
                    dy.setdefault(t,v)
        sy,st=s.off(dy[6]),s.off(dy[5]); s.names=[]; s.syms={}; s.addr={}
        for i in range((dy[5]-dy[6])//16):
            a,v,z,inf,o,sh=struct.unpack_from('<IIIBBH',d,sy+16*i); nm=s.cstr(st+a); s.names.append(nm)
            if sh and v: s.syms[nm]=(v,z); s.addr.setdefault(v&~1 if inf&15==2 else v,nm)
        s.got={}
        for tab,sz in ((23,2),(17,18)):
            for i in range(0,dy.get(sz,0),8):
                r,inf=struct.unpack_from('<II',d,s.off(dy[tab])+i)
                if inf>>8: s.got[r]=s.names[inf>>8]
        s.plt={}; im=lambda x:((x&255)>>(2*(x>>8&15))|(x&255)<<(32-2*(x>>8&15)))&0xffffffff if x>>8&15 else x&255
        for p in s.ph:
            if p[0]==1 and p[6]&1:
                for o in range(p[1],p[1]+p[4]-12,4):
                    a,b,c=struct.unpack_from('<III',d,o)
                    if a>>12==0xe28fc and b>>12==0xe28cc and c>>12==0xe5bcf:
                        v=o-p[1]+p[2]; t=v+8+im(a&0xfff)+im(b&0xfff)+(c&0xfff)
                        if t in s.got: s.plt[v]=s.got[t]
    def off(s,v):
        for p in s.ph:
            if p[0]==1 and p[2]<=v<p[2]+p[4]: return v-p[2]+p[1]
    def cstr(s,o): e=s.d.index(b'\0',o); return s.d[o:e].decode('latin1')
    def word(s,v): o=s.off(v); return struct.unpack_from('<I',s.d,o)[0] if o is not None else None
    def name(s,t): return s.plt.get(t) or (s.plt.get(t+4) and s.plt[t+4]) or s.addr.get(t) or s.addr.get(t&~1)
    def text(s,v):
        o=s.off(v)
        if o is None: return
        b=s.d[o:o+90]; e=b.find(b'\0')
        if e>=2 and all(32<=c<127 or c in(9,10) for c in b[:e]): return repr(b[:e].decode())
    def dis(s,v,n,th):
        n+=v&3; v&=~3
        o=s.off(v); t=tempfile.mkdtemp(); b=t+'/b'; open(b,'wb').write(s.d[o:o+n]); e=t+'/e'
        subprocess.run([OC,'-I','binary','-O','elf32-littlearm','--rename-section','.data=.text,code',b,e],check=True)
        x=subprocess.run([OD,'-D','-j','.text','--no-show-raw-insn','--no-print-imm-hex','--triple='+('thumbv7a' if th else 'armv7a'),e],capture_output=True,text=True).stdout
        reg={}
        for l in x.splitlines():
            m=re.match(r'\s*([0-9a-f]+):\s*(.*)',l)
            if not m: continue
            a=int(m[1],16)+v; i=re.sub(r'\s*<_binary[^>]*>','',m[2]); i=re.sub(r'\s*@ imm.*','',i).replace('\t',' '); note=''
            q=re.match(r'(blx?|b|cbn?z|b[a-z]{2}|bl[a-z]{2})(\.w|\.n)? (r\d+, )?0x([0-9a-f]+)$',i)
            if q: t=(int(q[4],16)+v)&0xffffffff; i=i[:i.rindex('0x')]+hex(t); nm=s.name(t); note=nm and f'<{nm}>' or ''; 
            q=re.match(r'(?:ldr|vldr)(?:\.w)? (\w+), \[pc.*@ 0x([0-9a-f]+)',i)
            if q:
                t=int(q[2],16)+v; w=s.word(t); i=i.split('@')[0].strip(); note=f'={w:#x}' if w is not None else ''; reg[q[1]]=w
            q=re.match(r'add (\w+), (?:pc, )?(?:\1, )?(?:pc|\w+)(?:, \1)?$',i)
            if q and 'pc' in i and reg.get(q[1]) is not None:
                t=(reg[q[1]]+a+(4 if th else 8))&0xffffffff; note=f'={t:#x} '+(s.text(t) or s.addr.get(t) or ''); reg[q[1]]=t
            q=re.match(r'ldr (\w+), \[(\w+), (\w+)\]$',i)
            if q and q[3] in reg and q[2] in reg and reg[q[3]] is not None and reg[q[2]] is not None:
                t=(reg[q[3]]+reg[q[2]])&0xffffffff; w=s.word(t); note='got '+str(s.got.get(t) or (w is not None and (s.addr.get(w) or hex(w))))
            print(f'{a:8x}: {i:44}{note}'.rstrip())
    def size(s,v):
        nx=min([a for a in s.addr if a>v&~1 and s.off(a)],default=v+400); return min(nx-(v&~1),6000)
def main():
    e=Elf(sys.argv[1])
    if sys.argv[2]=='-c':
        sym=sys.argv[3]; ctx=int(sys.argv[4]) if len(sys.argv)>4 else 24; d=e.d
        want={v for v,n in e.plt.items() if n==sym}|({e.syms[sym][0]&~1} if sym in e.syms else set()); want|={v-4 for v in list(want)}
        for p in e.ph:
            if p[0]!=1 or not p[6]&1: continue
            for o in range(p[1],p[1]+p[4]-4,2):
                v=o-p[1]+p[2]; h1,h2=struct.unpack_from('<HH',d,o)
                if h1&0xf800==0xf000 and h2&0xc000==0xc000:
                    S=h1>>10&1; i1=1-((h2>>13&1)^S); i2=1-((h2>>11&1)^S); im=(S<<24|i1<<23|i2<<22|(h1&0x3ff)<<12|(h2&0x7ff)<<1)-((1<<25) if S else 0)
                    t=v+4+im; t=t if h2&0x1000 else t&~3
                    if t in want:
                        f=max((a for a in e.addr if a<=v and e.off(a)),default=0); print(f'--- {hex(v)} in {e.addr.get(f)}+{v-f:#x}'); e.dis(v-2*ctx,4*ctx,True)
                if not v&3:
                    w=h1|h2<<16
                    if w>>24&0xf==0xb and w>>28!=0xf:
                        im=(w&0xffffff)-((1<<24) if w&0x800000 else 0)
                        if v+8+4*im in want: print('--- arm',hex(v)); e.dis(v-4*ctx,8*ctx,False)
        return
    for x in sys.argv[2:]:
        if x[:2]=='0x': a,_,n=x.partition(':'); v=int(a,16); n=int(n or '200',0); th=v&1
        else: v,n=e.syms[x]; th=v&1; n=n or e.size(v)
        print(f'<{x}> {v:#x} {n}'); e.dis(v&~1,n,th)
if __name__=='__main__': main()
