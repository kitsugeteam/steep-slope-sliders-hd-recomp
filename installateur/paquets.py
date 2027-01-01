# paquets.py : pieces.lzma (outils et morceaux du portage), fonds.bin (différences des fonds), licences.txt
import glob,lzma,os,shutil,struct
os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))); K='work/installateur/kit/'; S='work/installateur/res/'; R='installateur/ressources/'; L=(os.environ.get('MSYS2') or next(d for d in('D:/msys64','C:/msys64') if os.path.isdir(d)))+'/mingw64/share/licenses/'
os.makedirs(K+'jeu/menu_sounds',exist_ok=True); os.makedirs(S,exist_ok=True); shutil.copy(R+'icone.ico',K+'jeu/icone.ico')
for f in glob.glob(R+'menu_sounds/*.wav'): shutil.copy(f,K+'jeu/menu_sounds/')
A='''-m i386pep -Bdynamic --subsystem windows --no-insert-timestamp -s -o jeu.exe lib/crt2.o lib/crtbegin.o @OBJETS@ --major-image-version 0 --minor-image-version 0 -L lib -lwinhttp -lbcrypt -liphlpapi -lws2_32 -lgdi32 -lSDL3.dll -lz.dll -lswitchres -lchdr-static -lgdi32 -luser32 -ladvapi32 -lz.dll -lchdr-lzma -lzstd -lstdc++.dll -lmingw32 -lgcc_s -lgcc -lmingwex -lmsvcrt -lkernel32 -lpthread.dll -ladvapi32 -lshell32 -luser32 -lkernel32 -lmingw32 -lgcc_s -lgcc -lmingwex -lmsvcrt -lkernel32 lib/crtend.o'''
open(K+'cc/liens.modele','w').write(A)
T=["Steep Slope Sliders HD Recomp, by the Kitsuge Team","","The port is free software under the GNU General Public License, version 3 (text below). It is built on satrecomp by","tmcleroy. The source code of the port and of this installer is published with it on the project page:","https://github.com/kitsugeteam/steep-slope-sliders-hd-recomp","","The tools inside (GCC, GNU binutils, GMP, MPFR, MPC, isl, libiconv, gettext, Zstandard, zlib, Python, SDL 3, mingw-w64)","are unmodified builds of the MSYS2 project; their complete sources are at https://packages.msys2.org (mingw-w64-x86_64-*)","and https://repo.msys2.org/mingw/sources/. They keep their own licences, given below.","","No part of the game is included. Steep Slope Sliders belongs to its owners; this project is not affiliated with SEGA,","Cave or Victor Interactive Software."]
def met(t,f): T.extend(["","="*100,t,"="*100,"",open(f,encoding='utf-8',errors='replace').read().replace('\r','')])
met('satrecomp: GNU General Public License v3.0','satrecomp/LICENSE'); met('satrecomp: third-party notices','satrecomp/THIRD_PARTY_NOTICES.md')
vus=set()
for n in 'gcc libgcc libstdc++ binutils crt headers winpthreads libwinpthread SDL3 python3.14 zlib zstd gmp mpfr mpc isl libiconv gettext-runtime'.split():
    F=[f for f in glob.glob(L+n+'/**/*',recursive=True) if os.path.isfile(f)]
    if not F: T.extend(['','='*100,n+' : '+{'gmp':'GNU GMP, GNU Lesser General Public License v3 or GNU GPL v2, https://gmplib.org','mpfr':'GNU MPFR, GNU Lesser General Public License v3 or later, https://www.mpfr.org','mpc':'GNU MPC, GNU Lesser General Public License v3 or later, https://www.multiprecision.org/mpc','isl':'isl, MIT License, Copyright 2008-2009 Katholieke Universiteit Leuven and others, https://libisl.sourceforge.io'}[n]])
    for f in F:
        d=open(f,'rb').read()
        if d not in vus: vus.add(d); met(n+' : '+os.path.basename(f),f)
t='\r\n'.join('\n'.join(T).split('\n')); open(S+'licences.txt','w',encoding='utf-8-sig',newline='').write(t); open(K+'jeu/licences.txt','w',encoding='utf-8-sig',newline='').write(t)
def paquet(D,racine):
    F=sorted(os.path.join(a,f).replace('\\','/') for d in D for a,_,c in os.walk(d) for f in c)+[d for d in D if os.path.isfile(d)]
    o=[struct.pack('<i',len(F))]
    for f in F: n=f[len(racine):].encode(); b=open(f,'rb').read(); o+=[struct.pack('<i',len(n)),n,struct.pack('<i',len(b)),b]
    return b''.join(o)
p=paquet([K+'cc',K+'py',K+'jeu',K+'fabrique.exe',K+'adresses.txt'],K); z=lzma.compress(p,format=lzma.FORMAT_ALONE,filters=[{'id':lzma.FILTER_LZMA1,'preset':6,'dict_size':1<<26,'pb':2}])
z=z[:5]+struct.pack('<q',len(p))+z[13:]; open(S+'pieces.lzma','wb').write(z); open(S+'fonds.bin','wb').write(paquet([K+'dif'],K)); shutil.copy(K+'fabrique.exe',S+'fabrique.exe'); print('pieces',round(len(p)/1e6),'->',round(len(z)/1e6,1),'Mo')
