import re,sys,collections
S=sys.argv[1]
mv={}
for f in ('mob_db.txt','mob_db2.txt'):
    for l in open('/root/uAthena/db/'+f,encoding='latin-1'):
        p=l.rstrip('\n').split(',')
        if p[0].isdigit() and len(p)>40: mv[int(p[0])]=p
def rd(f):
    d=collections.defaultdict(list)
    for l in open(f,encoding='latin-1'):
        if l[:1].isdigit():
            p=l.rstrip('\n').split(','); d[int(p[0])].append(p)
    return d
O=rd('/root/uAthena/db/mob_skill_db.txt'); O2=rd('/root/uAthena/db/mob_skill_db2.txt')
R=rd(S+'/ms_mob_skill_db.txt')
M=[i for i,p in mv.items() if int(p[30] or 0)>0]
print(len(M),[ (i,mv[i][2]) for i in M])
print('override in db2:',[i for i in M if i in O2]); print('no skills:',[i for i in M if not O[i]]); print('not in rA:',[i for i in M if not R[i]])
print('=====')
M=sorted(set([i for i in M if O[i]]+[1873]))
def key(p): return (int(p[3]))
def row(p):  # state,lv,rate,cast,delay,target,cond,condv
    return dict(st=p[2],lv=int(p[4]),rate=int(p[5]),cast=int(p[6]),dl=int(p[7]),tg=p[9],c=p[10],cv=p[11])
f=lambda r:f"{r['st']} lv{r['lv']} {r['rate']/100:g}% cast{r['cast']} dl{r['dl']/1000:g}s {r['tg']} {r['c']}{r['cv'] if r['cv'] not in('','0') else ''}"
for i in M:
    p=mv[i]; print(f"\n### {i} {p[2]} lv{p[4]} hp{p[5]} atk{p[10]}-{p[11]} int{p[17]}")
    o=collections.defaultdict(list); r=collections.defaultdict(list)
    for x in O[i]: o[(int(x[3]),x[1].split('@')[1])].append(row(x))
    for x in R[i]: r[int(x[3])].append(row(x))
    for (k,n),rows in o.items():
        g={}
        for x in rows: g.setdefault(f({**x,'st':''}),[]).append(x['st'])
        h={}
        for x in r.get(k,[]): h.setdefault(f({**x,'st':''}),[]).append(x['st'])
        a=' ; '.join('/'.join(v)+q for q,v in g.items()); b=' ; '.join('/'.join(v)+q for q,v in h.items()) or '-'
        fl=[]
        rr=r.get(k,[])
        if rr:
            if max(x['lv'] for x in rows)>max(x['lv'] for x in rr): fl.append('LV+')
            if min(x['dl'] for x in rows)<min(x['dl'] for x in rr): fl.append('DL-')
            if max(x['rate'] for x in rows)>2*max(x['rate'] for x in rr): fl.append('RATE+')
            if {x['tg'] for x in rows}-{x['tg'] for x in rr}: fl.append('TG')
        elif R[i]: fl.append('EXTRA')
        if min(x['dl'] for x in rows)<3000 and max(x['rate'] for x in rows)>=3000: fl.append('SPAM')
        print(f"{k} {n} [{','.join(fl)}]\n   our {a}\n   rA  {b}")
