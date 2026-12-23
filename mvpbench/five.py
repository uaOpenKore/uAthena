"""five.py ROOT RA_FILE LEVELS(json): the 4 self-aimed boss skills -> target; skill rows of the 5 MVPs that had none, from rAthena."""
import sys,json
root,ra,lv=sys.argv[1:4]; LV={tuple(map(int,k.split(','))):v for k,v in json.loads(lv).items()}
p=root+'/db/mob_skill_db.txt'; s=open(p,encoding='latin-1',newline='').read(); nl='\r\n' if '\r\n' in s else '\n'
out=[];n=0
for l in s.split(nl):
    f=l.split(',')
    if f[0].isdigit() and (int(f[0]),int(f[3])) in((1719,654),(1768,654),(1832,654),(1785,660)) and f[9]=='self':
        f[9]='target'; f[4]=str(LV.get((int(f[0]),int(f[3])),f[4])); l=','.join(f); n+=1
    out.append(l)
assert n==5,n
ids=(1885,2068,2087,2156,2165); names={1885:'Gorynych',2068:'Boitata',2087:'Scaraba Queen',2156:'Leak',2165:'Gold Queen Scaraba'}
assert not any(l.split(',')[0] in map(str,ids) for l in out)
# (mob, skill) -> (rate, delay): less often than rAthena
SLOW={(1885,17):(None,5000),(2156,215):(1000,15000),(2156,662):(3000,30000),(2156,659):(3000,40000),(2156,677):(2000,40000),(2156,663):(2000,40000),(2156,665):(2000,40000),(2156,678):(1000,40000),(2156,668):(1000,40000),(2087,344):(1000,30000),(2165,344):(1000,30000),(2087,663):(3000,40000),(2165,663):(3000,40000),(2165,91):(3000,5000),(2087,91):(2000,5000)}
add=[]
for l in open(ra,encoding='utf-8'):
    l=l.rstrip('\r\n'); f=l.split(',')
    if not f[0].isdigit() or int(f[0]) not in ids: continue
    i,k=int(f[0]),int(f[3])
    if f[10]=='onspawn': continue                        # the slaves come with the slavele rows
    if (i,k)==(1885,350): pass
    f=f[:18]; f+=['']*(18-len(f)); f[1]=names[i]+'@'+f[1].split('@')[1]
    if (i,k) in LV: f[4]=str(min(int(f[4]),LV[i,k]))
    if (i,k) in SLOW:
        r,d=SLOW[i,k]
        if r: f[5]=str(min(int(f[5]),r))
        f[7]=str(max(int(f[7]),d))
    if f[11]=='' : f[11]='0'
    add.append(','.join(f))
while out and out[-1]=='': out.pop()
out+=['','// MVPs of the later maps: rows of rAthena, levels fitted to 20k HP characters (S. 23.12)']+add+['']
open(p,'w',encoding='latin-1',newline='').write(nl.join(out)); print('added',len(add),'changed',n)
