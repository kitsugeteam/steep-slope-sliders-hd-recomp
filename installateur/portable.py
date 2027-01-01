# portable.py : le zip portable de la version, a mettre dans la release a cote de l'installateur (apres PORTABLE=1 construit.sh EMPREINTE)
import json,re,sys,zipfile
from pathlib import Path
R=Path(__file__).resolve().parent; W=R.parent/'work/installateur'; V=re.search(r'Version = "([\d.]+)"',(R/'src/Jeu.cs').read_text(encoding='utf-8'))[1]; P=(R/'src/Portable.cs').read_text(encoding='utf-8')
L=(R/'portable/README.txt').read_text(encoding='utf-8'); assert f'Recomp {V},' in L and P.count(f'"{V}.0"')==2,'version a changer dans README.txt ou Portable.cs'
M=(R/'portable/recomplauncher.json').read_text(encoding='utf-8')
# --- le fichier contre le schema officiel (copie dans work/recomplauncher/sdk)
F=R.parent/'work/recomplauncher/sdk/recomplauncher.schema.json'
if not F.exists(): import urllib.request; F.parent.mkdir(parents=True,exist_ok=True); F.write_bytes(urllib.request.urlopen('https://raw.githubusercontent.com/elripalda/RecompLauncher/main/docs/recomplauncher.schema.json',timeout=30).read())
S=json.loads(F.read_text(encoding='utf-8')); CONNUS={'$ref','$schema','$id','title','description','default','definitions','type','required','properties','additionalProperties','propertyNames','items','minItems','maxItems','uniqueItems','enum','const','pattern','minLength','maxLength','minimum','maximum','exclusiveMinimum','anyOf','oneOf','allOf','not','if','then','else','examples','format','deprecated','minProperties','maxProperties','contains','$comment','dependencies'}
TY={'object':dict,'array':list,'string':str,'boolean':bool,'null':type(None)}
def verifie(s,v,o='$'):
    if s is True or s is False: return [] if s else [o+': interdit']
    assert not set(s)-CONNUS,set(s)-CONNUS; E=[]
    if '$ref' in s:
        t=S
        for k in s['$ref'][2:].split('/'): t=t[k]
        return verifie(t,v,o)
    if 'type' in s:
        T=s['type'] if isinstance(s['type'],list) else [s['type']]
        if not any(isinstance(v,(int,float)) and not isinstance(v,bool) and (t=='number' or v==int(v)) if t in('number','integer') else isinstance(v,TY[t]) for t in T): return [f'{o}: type {T}']
    if 'enum' in s and v not in s['enum']: E.append(f'{o}: pas dans la liste')
    if 'const' in s and v!=s['const']: E.append(f'{o}: valeur')
    if isinstance(v,str):
        if 'pattern' in s and not re.search(s['pattern'],v): E.append(f'{o}: motif {s["pattern"]}')
        if len(v)>s.get('maxLength',1<<30) or len(v)<s.get('minLength',0): E.append(f'{o}: longueur')
    if isinstance(v,(int,float)) and not isinstance(v,bool) and (v<s.get('minimum',v) or v>s.get('maximum',v)): E.append(f'{o}: borne')
    if isinstance(v,dict):
        E+=[f'{o}: manque {k}' for k in s.get('required',[]) if k not in v]
        if len(v)<s.get('minProperties',0): E.append(f'{o}: trop peu')
        for k,x in v.items():
            if 'propertyNames' in s: E+=verifie(s['propertyNames'],k,o+'.'+k)
            E+=verifie(s['properties'][k],x,o+'.'+k) if k in s.get('properties',{}) else verifie(s.get('additionalProperties',True),x,o+'.'+k)
    if isinstance(v,list):
        if not s.get('minItems',0)<=len(v)<=s.get('maxItems',1<<30): E.append(f'{o}: nombre')
        if s.get('uniqueItems') and len({json.dumps(x) for x in v})<len(v): E.append(f'{o}: doublon')
        for i,x in enumerate(v):
            if 'items' in s: E+=verifie(s['items'],x,f'{o}[{i}]')
    for x in s.get('allOf',[]): E+=verifie(x,v,o)
    for c in('anyOf','oneOf'):
        if c in s:
            R_=[verifie(x,v,o) for x in s[c]]; n=sum(not r for r in R_)
            if n==0 or c=='oneOf' and n>1: E.append(f'{o}: {c} {n} {min(R_,key=len)}')
    if 'not' in s and not verifie(s['not'],v,o): E.append(f'{o}: not')
    if 'if' in s: E+=verifie(s.get('then',True) if not verifie(s['if'],v,o) else s.get('else',True),v,o)
    return E
E=verifie(S,json.loads(M)); print('schema :',E or 'conforme')
mauvais=json.loads(M); mauvais['inputs'][0]['role']='x'; mauvais['strat']=1; print('temoin :',len(verifie(S,mauvais)),'erreurs vues sur un fichier faux'); assert not E and verifie(S,mauvais)
# --- le zip
(R/'sortie').mkdir(exist_ok=True); o=R/f'sortie/SteepSlopeSlidersHD-{V}-Windows-x64.zip'; crlf=lambda t:t.replace('\r','').replace('\n','\r\n').encode()
with zipfile.ZipFile(o,'w',zipfile.ZIP_DEFLATED,compresslevel=6) as z:
    def met(n,b): i=zipfile.ZipInfo(n,(2027,1,1,0,0,0)); i.compress_type=zipfile.ZIP_DEFLATED; z.writestr(i,b)
    met('SteepSlopeSlidersHD.exe',(W/'portable/SteepSlopeSlidersHD.exe').read_bytes()); met('recomplauncher.json',crlf(M)); met('README.txt',crlf(L)); met('LICENSES.txt',(W/'res/licences.txt').read_bytes())
print(o.name,round(o.stat().st_size/1e6,1),'Mo')
