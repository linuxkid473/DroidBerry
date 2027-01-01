#!/usr/bin/env python3
"""callers.py ELF symbol [context]: disassembles (Thumb and ARM) around every call to an imported or local symbol."""
import sys,struct,subprocess,glob,re,runpy,io,contextlib,os,tempfile
f,sym=sys.argv[1:3]; ctx=int(sys.argv[3]) if len(sys.argv)>3 else 24
sys.argv=['dis.py',f,'0x10','4']
with contextlib.redirect_stdout(io.StringIO()):
    try: g=runpy.run_path(os.path.join(os.path.dirname(os.path.abspath(__file__)),'dis.py'))
    except SystemExit: g={}
d=g['d']; ph=g['ph']; plt=g['plt']; syms=g['syms']
want={v for v,n in plt.items() if n==sym}|({syms[sym][0]&~1} if sym in syms else set())
# Thumb callers reach the PLT through a "bx pc; nop" stub just before the ARM entry
want|={v-4 for v in list(want)}
od=glob.glob('/opt/homebrew/share/android-commandlinetools/ndk/28*/toolchains/llvm/prebuilt/*/bin/llvm-objdump')[0]; oc=od.replace('objdump','objcopy')
def dis(v,n,th):
    o=g['off'](v); t=tempfile.mkdtemp(); b=t+'/b'; open(b,'wb').write(d[o:o+n]); e=t+'/e'
    subprocess.run([oc,'-I','binary','-O','elf32-littlearm','--rename-section','.data=.text,code',b,e],check=True)
    x=subprocess.run([od,'-D','-j','.text','--no-show-raw-insn','--triple='+('thumbv7a' if th else 'armv7a'),e],capture_output=True,text=True).stdout
    print(f'--- {"thumb" if th else "arm"} 0x{v:x}')
    for l in x.splitlines():
        m=re.match(r'\s*([0-9a-f]+):\s*(.*)',l)
        if not m: continue
        a=int(m[1],16)+v; s=m[2]
        def fix(k):
            t=int(k[0],16)+v; return hex(t)+(' <'+(plt.get(t) or plt.get(t+4) or g['addr'].get(t,''))+'>' if (plt.get(t) or plt.get(t+4) or g['addr'].get(t)) else '')
        if re.match(r'(b|bl|blx|cbz|cbnz|b[a-z]{2}|blx?[a-z]{2})(\.w|\.n)?\t',s): s=re.sub(r'0x[0-9a-f]+',fix,s,count=1)
        elif '@ 0x' in s: s=re.sub(r'(?<=@ )0x[0-9a-f]+',lambda k:hex(int(k[0],16)+v),s)
        print(f'{a:8x}: {s}')
for p in ph:
    if p[0]!=1 or not p[6]&1: continue
    for o in range(p[1],p[1]+p[4]-4,2):
        v=o-p[1]+p[2]; h1,h2=struct.unpack_from('<HH',d,o)
        if h1&0xf800==0xf000 and h2&0xc000==0xc000:
            S=h1>>10&1; j1=h2>>13&1; j2=h2>>11&1; i1=1-(j1^S); i2=1-(j2^S); im=(S<<24|i1<<23|i2<<22|(h1&0x3ff)<<12|(h2&0x7ff)<<1); im-=(1<<25) if S else 0
            t=v+4+im; t=t if h2&0x1000 else t&~3
            if t in want: dis((v-2*ctx)&~1,4*ctx,True)
        if not v&3:
            w=struct.unpack_from('<I',d,o)[0]
            if w>>24&0xf==0xb and w>>28!=0xf:
                im=w&0xffffff; im-=(1<<24) if im&0x800000 else 0
                if v+8+4*im in want: dis(v-4*ctx,8*ctx,False)
