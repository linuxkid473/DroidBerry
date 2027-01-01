#!/usr/bin/env python3
"""prune-apps.py USERDIR: drops apps whose files were not imported from the registered list, the home screen order and
the navigator's records. The navigator crashes on an ordered app that does not exist at first start.
Originals are kept in USERDIR.orig, outside the tree. Prints the changed files, relative to USERDIR."""
import glob,os,re,sys
u=os.path.normpath(sys.argv[1]); keep=u+'.orig'; have=set(os.listdir(u+'/apps'))
def lines(p):
    o=keep+'/'+p
    if not os.path.exists(o): os.makedirs(os.path.dirname(o),exist_ok=True); open(o,'wb').write(open(u+'/'+p,'rb').read())
    return open(o,encoding='utf-8',errors='surrogateescape').read().splitlines(True)
key=lambda l: re.split(r'[,:]',re.sub(r'^\[[^]]*\]','',l.rstrip('\n')),maxsplit=1)[0]
reg='var/pps/system/installer/registeredapps/applications'
if os.path.exists(u+'.applications'): os.makedirs(os.path.dirname(keep+'/'+reg),exist_ok=True); os.replace(u+'.applications',keep+'/'+reg)
gone={key(l) for l in lines(reg) if not l.startswith('@')}-have
files=[reg,'var/pps/system/navigator/applications/applications','var/pps/system/installer/appdetails/applications']+[f[len(u)+1:] for f in sorted(glob.glob(u+'/var/etc/default_*'))]
for p in files:
    if not os.path.isfile(u+'/'+p): continue
    a=lines(p); b=[l for l in a if key(l) not in gone]
    open(u+'/'+p,'w',encoding='utf-8',errors='surrogateescape').writelines(b); print(p)
