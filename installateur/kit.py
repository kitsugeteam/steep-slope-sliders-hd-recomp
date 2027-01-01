# kit.py : rassemble le compilateur réduit, le traducteur et les pièces du portage dans work/installateur/kit
import glob,os,re,shutil,subprocess,sys
os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))); M=(os.environ.get('MSYS2') or next(d for d in('D:/msys64','C:/msys64') if os.path.isdir(d)))+'/mingw64/'; G=sorted(glob.glob(M+'lib/gcc/x86_64-w64-mingw32/*/'))[-1].replace('\\','/'); K='work/installateur/kit/'; B='build/public/'
os.environ['PATH']=M.replace('/','\\')+'bin;'+os.environ['PATH']
def met(src,dst):
    os.makedirs(os.path.dirname(K+dst),exist_ok=True); shutil.copy2(src,K+dst)
def dlls(exe,to,vu):
    for n in re.findall(r'DLL Name: (\S+)',subprocess.run([M+'bin/objdump.exe','-p',exe],capture_output=True,text=True).stdout):
        if n not in vu and os.path.exists(M+'bin/'+n): vu.add(n); met(M+'bin/'+n,to+n); dlls(M+'bin/'+n,to,vu)
for d in ('cc','py','jeu'): shutil.rmtree(K+d,ignore_errors=True)
vu=set()
for e in (G+'cc1plus.exe',M+'bin/as.exe',M+'bin/ld.exe'): met(e,'cc/'+os.path.basename(e)); dlls(e,'cc/',vu)
# (allégé une seule fois par version du compilateur : strip y écrit la date, et les morceaux gardés chez le joueur ne resserviraient plus)
import hashlib
A='work/installateur/cc1plus_'+hashlib.sha256(open(G+'cc1plus.exe','rb').read()).hexdigest()[:12]+'.exe'
if not os.path.exists(A): subprocess.run([M+'bin/strip.exe',K+'cc/cc1plus.exe'],check=True); shutil.copy2(K+'cc/cc1plus.exe',A)
shutil.copy2(A,K+'cc/cc1plus.exe')
for n in 'advapi32 bcrypt winhttp gcc_s gdi32 iphlpapi kernel32 mingw32 mingwex msvcrt pthread.dll shell32 stdc++.dll user32 ws2_32 SDL3.dll z.dll'.split(): met(f'{M}lib/lib{n}.a',f'cc/lib/lib{n}.a')
met(G+'libgcc.a','cc/lib/libgcc.a'); met(M+'lib/crt2.o','cc/lib/crt2.o')
for n in ('crtbegin.o','crtend.o'): met(G+n,'cc/lib/'+n)
D=B+'_deps/libchdr-build/'
for a in (B+'libswitchres.a',D+'libchdr-static.a',D+'deps/lzma-26.02/libchdr-lzma.a',D+'deps/zstd-1.5.7/libzstd.a'): met(a,'cc/lib/'+os.path.basename(a))
O=[o for o in re.findall(r'\S+\.obj',[l for l in open(B+'build.ninja') if l.startswith('build steepslopesliders.exe')][0].split('|')[0]) if 'no_blocks' not in o]
for i,o in enumerate(O): met(B+o.replace('$:',':'),f'cc/obj/{i:02d}_{os.path.basename(o)[:-8]}.o')
met('work/installateur/utf8.o','cc/obj/99_manifeste.o')
# un seul en-tête, déjà préparé, au lieu de tous ceux du compilateur
F=['-DNDEBUG','-DSATRECOMP_OWN_MACHINE','-DSATRECOMP_PAD_SAME_NAMES','-DSATRECOMP_COMBOS=""','-DSATRECOMP_TOUCH=""','-DSATRECOMP_VERSION="0"']
os.makedirs('work/installateur/cc',exist_ok=True); open('work/installateur/cc/pre.cpp','w',newline='\n').write('#include "block_native.h"\n#include "block_ops.h"\n')
subprocess.run([M+'bin/g++.exe','-O3','-std=gnu++20',*F,'-Isatrecomp/runtime','-Isatrecomp/port','-E','-dD','-P','work/installateur/cc/pre.cpp','-o',K+'cc/moteur.h'],check=True)
t=open(K+'cc/moteur.h').read(); open(K+'cc/block_native.h','w',newline='\n').write('#pragma once\n'+t); os.remove(K+'cc/moteur.h')
open(K+'cc/block_ops.h','w').write('#pragma once\n'); open(K+'cc/blocks.h','w',newline='\n').write('#pragma once\n#include "block_native.h"\n')
# le traducteur de satrecomp et juste assez de Python
for n in ('recomp','sh2emit','sh2dis'): met(f'satrecomp/tools/{n}.py',f'py/{n}.py')
met('satrecomp/machine/sh2_ops.h','py/sh2_ops.h')
met(M+'bin/python3.exe','py/python3.exe'); dlls(M+'bin/python3.exe','py/',set())
# (les modules r?ellement charg?s par une vraie traduction, relev?s ? la fin)
ST='0600F99E 0600FCFA 060156E2 0600A95E 0600A9E6 0600D01C 0600B57E 0600B94A 06017480 060175C6 060055B6 06019A6E 06016CF4 0600B44C 0600B472 0600AD8A'
V=subprocess.run([M+'bin/python3.exe','-S','-c',"import sys;sys.path.insert(0,'satrecomp/tools');import recomp,encodings.cp1252,encodings.utf_8,encodings.ascii,encodings.latin_1,encodings.mbcs,encodings.cp437,encodings.cp850;sys.argv=['r','--blocks','work/installateur/blocks.txt','--ops','satrecomp/machine/sh2_ops.h','--out','work/installateur/gen_essai','--stops','"+ST+"','--region','00200000-00300000','--region','06002000-08000000'];recomp.main();print('\\n'.join(m.__file__ for m in list(sys.modules.values()) if getattr(m,'__file__',None)))"],capture_output=True,text=True).stdout.split('\n')
for f in V:
    f=f.strip().replace('\\','/')
    if '/lib/python3.14/' in f: met(f,'py/lib/python3.14/'+f.split('/lib/python3.14/')[1])
for n in ('SDL3.dll','libgcc_s_seh-1.dll','libiconv-2.dll','libstdc++-6.dll','libwinpthread-1.dll','libz-1.dll'): met(M+'bin/'+n,'jeu/'+n)
def poids(d): return sum(os.path.getsize(os.path.join(a,f)) for a,_,c in os.walk(d) for f in c)/1e6
for d in sorted(os.listdir(K)): print(d,round(poids(K+d) if os.path.isdir(K+d) else os.path.getsize(K+d)/1e6,1),'Mo')
