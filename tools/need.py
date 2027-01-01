#!/usr/bin/env python3
"""need.py ROOT ELF: prints the library closure of a program and, with --imports LIB, what it imports from a library."""
import struct,sys,os
root=sys.argv[1]; dirs=[root+'/boot/proc/boot']+[root+'/os/'+d for d in ('lib','usr/lib','lib/dll','usr/lib/qt4/lib','usr/lib/graphics','lib/dll/mmedia')]
def info(f):
    d=open(f,'rb').read(); u=lambda o:struct.unpack_from('<I',d,o)[0]
    if d[:4]!=b'\x7fELF': return [],[],[]
    pho=u(28); n=struct.unpack_from('<H',d,44)[0]; ph=[struct.unpack_from('<8I',d,pho+32*i) for i in range(n)]
    off=lambda v:next((v-p[2]+p[1] for p in ph if p[0]==1 and p[2]<=v<p[2]+p[4]),None)
    dy=[]; 
    for p in ph:
        if p[0]==2:
            for i in range(0,p[4],8):
                t,v=struct.unpack_from('<iI',d,p[1]+i)
                if not t: break
                dy.append((t,v))
    D=dict(dy); st=off(D[5]); s=lambda a:d[st+a:d.index(b'\0',st+a)].decode('latin1')
    sy=off(D[6]); cnt=(D[5]-D[6])//16; imp=[]; ex=[]
    for i in range(1,cnt):
        a,v,z,inf,o,sh=struct.unpack_from('<IIIBBH',d,sy+16*i); (ex if sh else imp).append(s(a))
    return [s(v) for t,v in dy if t==1],imp,ex
def find(n):
    for x in dirs:
        if os.path.exists(x+'/'+n): return os.path.realpath(x+'/'+n)
if __name__=='__main__':
    seen={}; q=[sys.argv[2]]; miss=set()
    while q:
        f=q.pop(0)
        if f in seen: continue
        seen[f]=info(f)
        for n in seen[f][0]:
            p=find(n)
            if p: q.append(p)
            else: miss.add(n)
    if len(sys.argv)>3:
        lib=set(info(find(sys.argv[3]))[2]); use={}
        for f,(a,imp,e) in seen.items():
            for i in imp:
                if i in lib: use.setdefault(i,[]).append(os.path.basename(f))
        for k in sorted(use): print(k,','.join(use[k][:4]))
        print(len(use),'used of',len(lib))
    else: print(len(seen),'files:',' '.join(os.path.basename(f) for f in seen)); print('missing:',miss)
