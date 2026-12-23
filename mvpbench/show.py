import sys,collections
S=sys.argv[1]; lim=(int(sys.argv[3]),int(sys.argv[4])) if len(sys.argv)>4 else (20000,12000)
rows=collections.defaultdict(list); nm={}
for l in open('/root/uAthena/db/mob_skill_db.txt',encoding='latin-1'):
    p=l.split(',')
    if p[0].isdigit(): rows[(int(p[0]),int(p[3]),int(p[4]))].append(p); nm[int(p[0])]=p[1].split('@')[0]
ra=collections.defaultdict(set)
for l in open(S+'/ms_mob_skill_db.txt',encoding='latin-1'):
    p=l.split(',')
    if p[0].isdigit(): ra[(int(p[0]),int(p[3]))].add(int(p[4]))
n=0
for l in open(sys.argv[2],encoding='latin-1'):
    if not l.startswith('DMG|'): continue
    m,k,lv,t,rm,rav,tm,tav,dv=map(int,l.strip().split('|')[1:])
    if rm>lim[0] or tm>lim[1]:
        n+=1; R=rows.get((m,k,lv),[])
        print(m,nm.get(m,'?')[:20],(R[0][1].split('@')[1] if R else 'ATTACK'),'lv',lv,'W' if t==1 else 'M',f'raw {rm} typ {tm} hits {dv}','; '.join(f"{r[2]} {int(r[5])/100:g}% c{r[6]} d{int(r[7])/1000:g} {r[9]} {r[10]}{r[11]}" for r in R),'rA',sorted(ra[(m,k)]))
print(n)
