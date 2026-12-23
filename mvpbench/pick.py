import sys,collections
S=sys.argv[1]; D=collections.defaultdict(dict); nm={}
for l in open('/root/uAthena/db/mob_skill_db.txt',encoding='latin-1'):
    p=l.split(',')
    if p[0].isdigit(): nm[(int(p[0]),int(p[3]))]=p[1]
for l in open(S+'/mvp/dmgl.txt',encoding='latin-1'):
    if l.startswith('DMG|'):
        m,k,lv,t,rm,ra,tm,ta,dv=map(int,l.strip().split('|')[1:]); D[(m,k)][lv]=(rm,tm)
for (m,k),d in D.items():
    if not k or m==1502: continue
    top=max(d)
    if d[top][1]>13500 or d[top][0]>27800:
        ok=[l for l in d if d[l][1]<=13000]; b=max(ok) if ok else None
        print(m,nm.get((m,k)),f'lv {top} {d[top]} ->',(b,d[b]) if b else ('NONE',1,d[1]))
