# fonds_dif.py NOMS... : art/fonds/hd/X.png -> work/installateur/kit/dif/X.dif (différences avec le fond du disque agrandi)
import json,lzma,os,subprocess,sys
from PIL import Image
T='work/installateur/'; U=json.load(open('art/fonds/origine/disque/unites.json')); os.makedirs(T+'kit/dif',exist_ok=True)
for n in sys.argv[1:] or U:
    u=U[n]; a,b=f'{T}dif/{n}.rgb',f'{T}dif/{n}.bin'
    open(a,'wb').write(Image.open(f'art/fonds/hd/{n}.png').convert('RGB').tobytes())
    subprocess.run([os.path.abspath(T+'kit/fabrique.exe'),'differences','disc/SteepSlopeSliders.cue',a,n,str(u['y0']),str(u['y1']),str(u['L']),str(int(u['miroir'])),b],check=True,stdout=subprocess.DEVNULL)
    d=open(b,'rb').read(); z=lzma.compress(d[24:],format=lzma.FORMAT_ALONE,filters=[{'id':lzma.FILTER_LZMA1,'preset':6,'dict_size':1<<24,'lc':0,'lp':0,'pb':0}])
    open(f'{T}kit/dif/{n}.dif','wb').write(d[:24]+z); os.remove(a); os.remove(b)
