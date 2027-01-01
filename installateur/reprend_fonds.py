# reprend_fonds.py FICHIER : reprend les fonds HD (kit/dif/*.dif) dans une version publiee, le zip portable ou l'installateur
# The HD backdrops (upscaled with Gemini, kept as differences) are too heavy for the repository: this takes them back from a released zip or installer.
import os,struct,sys,zipfile
b=open(sys.argv[1],'rb').read()
if b[:2]==b'PK': b=zipfile.ZipFile(sys.argv[1]).read('SteepSlopeSlidersHD.exe')
os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
n=b'dif/BACK10.dif'; i=b.find(struct.pack('<i',len(n))+n)
if i<4: sys.exit('fonds.bin not found in this file')
N,=struct.unpack_from('<i',b,i-4); p=i; K='work/installateur/kit/'; os.makedirs(K+'dif',exist_ok=True)
for _ in range(N):
    l,=struct.unpack_from('<i',b,p); nom=b[p+4:p+4+l].decode(); p+=4+l; t,=struct.unpack_from('<i',b,p)
    assert nom.startswith('dif/') and '/' not in nom[4:] and '..' not in nom
    open(K+nom,'wb').write(b[p+4:p+4+t]); p+=4+t
print(N,'backdrops')
