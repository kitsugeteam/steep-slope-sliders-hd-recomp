# habillage.py : images et sons originaux de l'installateur et de la version partagée (rien ne vient du disque ni de Sega)
import os,sys,wave,subprocess,math,random,numpy as np
from PIL import Image,ImageDraw,ImageFilter
os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))); R='installateur/ressources/'; T='work/installateur/'
def ecrit(lignes,W=2560,H=1440):  # notre lettrage, dessiné pour le portage
    f=T+'l.raw'; k=W/640; e=f'N {W} {H} {f}\n'+''.join(f'T {x*k} {y*k} {t*k} {a} {s} {m}\n' for x,y,t,a,s,m in lignes)
    subprocess.run([os.path.abspath('art/trailer/ecrire.exe')],input=e,text=True,check=True,env=dict(os.environ,PATH='D:\\msys64\\mingw64\\bin;'+os.environ['PATH']))
    c=Image.frombytes('RGBA',(W,H),open(f,'rb').read()); os.remove(f); return c.crop(c.getbbox())
t=ecrit([(320,150,35,0,1,'STEEP SLOPE SLIDERS')]); t.resize((1400,round(1400*t.height/t.width)),Image.LANCZOS).save(R+'titre.png')
def montagne(W,H):  # ciel, trois rangs de montagnes, la pente
    S=2; w,h=W*S,H*S; y=np.linspace(0,1,h)[:,None,None]; c=np.array([[14,22,54]])*(1-y)+np.array([[96,138,196]])*y
    im=Image.fromarray(np.broadcast_to(c,(h,w,3)).astype('u1').copy()); d=ImageDraw.Draw(im); rnd=random.Random(7)
    def rang(base,haut,pas,coul,neige):
        P=[(-pas,base)]; x=-pas
        while x<w+pas: P.append((x,base-haut*rnd.uniform(.35,1))); x+=pas*rnd.uniform(.5,1); P.append((x,base-haut*rnd.uniform(.05,.3))); x+=pas*rnd.uniform(.4,.8)
        d.polygon(P+[(w+pas,h),(-pas,h)],fill=coul)
        for a,b,e in zip(P,P[1:],P[2:]):
            if b[1]<a[1] and b[1]<e[1]:
                k=.42; g=(b[0]+(a[0]-b[0])*k,b[1]+(a[1]-b[1])*k); r=(b[0]+(e[0]-b[0])*k,b[1]+(e[1]-b[1])*k); m=(b[0]+(r[0]-g[0])*.08,b[1]+(max(g[1],r[1])-b[1])*.62)
                d.polygon([g,b,r,((m[0]+r[0])/2,r[1]-(r[1]-b[1])*.2),m,((m[0]+g[0])/2,g[1]-(g[1]-b[1])*.15)],fill=neige)
    rang(h*.66,h*.40,w*.16,(66,96,152),(176,198,228)); rang(h*.80,h*.34,w*.13,(38,58,108),(212,226,242))
    d.polygon([(0,h*.80),(w,h*.66),(w,h),(0,h)],fill=(232,240,250)); d.polygon([(0,h*.90),(w,h*.80),(w,h),(0,h)],fill=(212,226,242))
    return im.resize((W,H),Image.LANCZOS)
f=montagne(1500,1000); d=ImageDraw.Draw(f,'RGBA'); r=random.Random(3)
for _ in range(230):
    x,y,z=r.uniform(0,1500),r.uniform(0,1000),r.choice((1.5,2,2.5,3.5)); d.ellipse([x-z,y-z,x+z,y+z],fill=(255,255,255,r.randint(90,220)))
f.save(R+'fond.png')
i=montagne(1024,1024).convert('RGBA'); s=ecrit([(320,150,120,0,1,'S')]); k=760/s.height; s=s.resize((round(s.width*k),760),Image.LANCZOS); i.alpha_composite(s,((1024-s.width)//2,120))
m=Image.new('L',(1024,1024),0); ImageDraw.Draw(m).rounded_rectangle([0,0,1023,1023],200,fill=255); i.putalpha(m); i.resize((256,256),Image.LANCZOS).save(R+'icone.ico',sizes=[(256,256),(64,64),(48,48),(32,32),(16,16)]); i.resize((256,256),Image.LANCZOS).save('work/verif/icone.png')
e=Image.open('/Dev/sakura3_fr_installateur/ressources/equipe.png'.replace('/Dev','D:/Dev')).convert('RGBA'); e.save(R+'equipe.png'); print('equipe',e.size)
# sons du menu : petites cloches de verre, brèves, faites ici
F=44100; os.makedirs(R+'menu_sounds',exist_ok=True)
def cloche(f,duree,vol=1,att=.002):
    n=int(F*duree); t=np.arange(n)/F
    x=sum(a*np.sin(2*np.pi*f*h*t)*np.exp(-t*(5+3*j)/duree) for j,(h,a) in enumerate(((1,1),(2.01,.35),(3.98,.16),(6.1,.06))))
    return vol*x*np.minimum(1,t/att)*np.minimum(1,(n-np.arange(n))/(F*.01))
def son(nom,notes,duree,crete):
    o=np.zeros((int(F*duree),2))
    for t0,f,l,v,p in notes:
        c=cloche(f,l,v); a=int(t0*F); c=c[:len(o)-a]; o[a:a+len(c),0]+=c*math.cos(p*math.pi/2); o[a:a+len(c),1]+=c*math.sin(p*math.pi/2)
    o*=crete/np.abs(o).max(); w=wave.open(R+'menu_sounds/'+nom+'.wav','wb'); w.setparams((2,2,F,0,'NONE','')); w.writeframes((o*32767).astype('<i2').tobytes()); w.close()
E5,A5,B5,Cs6,E6,A6=659.3,880,987.8,1108.7,1318.5,1760
son('curseur',[(0,E6,.12,1,.5)],.14,.16); son('curseur_fort',[(0,E5,.14,1,.5)],.16,.2)
son('valider',[(0,A5,.12,.8,.45),(.06,E6,.26,1,.55)],.34,.36)
son('ecran_ouvre',[(0,A5,.2,.8,.3),(.07,Cs6,.2,.8,.5),(.14,E6,.36,1,.7)],.52,.34)
son('menu_apparait',[(0,E5,.3,.7,.3),(.06,A5,.3,.8,.45),(.12,Cs6,.3,.8,.6),(.18,A6,.38,.7,.7)],.58,.34)
son('question',[(0,B5,.2,1,.5),(.16,A5,.32,1,.5)],.5,.36); son('sortie_enregistre',[(0,E6,.2,.9,.6),(.09,A5,.36,1,.4)],.48,.34)

# le retour : une bulle qui monte puis rebondit en descendant (le même esprit que la touche B de la console, refaite ici)
def bulle(duree=.5,crete=.34):
    n=int(F*duree); t=np.arange(n)/F
    T=[0,.03,.075,.12,.15,.17]; H=[330,280,350,560,1150,1330]
    rebonds=[1330,960,1120,800,940,690,800,585,680,500,580,440,520]; T+=[.19+k*.024 for k in range(len(rebonds))]; H+=rebonds
    f=np.interp(t,T,H); p=2*np.pi*np.cumsum(f)/F; e=np.minimum(1,t/.003)*np.exp(-np.maximum(t-.13,0)/.085)*np.minimum(1,(n-np.arange(n))/(F*.02))
    x=(np.sin(p+.55*np.sin(p))+.18*np.sin(2*p))*e; o=np.stack([x,np.roll(x,int(F*.0006))],1); o*=crete/np.abs(o).max()
    w=wave.open(R+'menu_sounds/annuler.wav','wb'); w.setparams((2,2,F,0,'NONE','')); w.writeframes((o*32767).astype('<i2').tobytes()); w.close()
bulle()
