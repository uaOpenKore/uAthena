import sys,io,contextlib,random
S=sys.argv[1]; src=open(S+'/mvp/a.py').read().split("print('=====')")[0]
with contextlib.redirect_stdout(io.StringIO()): exec(src)
M=sorted(set([i for i in M if O[i]]+[1873])); random.seed(1)
NOEV={'always','myhpltmaxrate','slavele','slavelt','attackpcgt','attackpcge'}
def sim(i,state,step,rowkey,hp=25,T=600000):  # step
    rows=[(x[1].split('@')[1],int(x[3]),int(x[5]),int(x[6]),int(x[7]),x[10],x[11]) for x in O[i] if x[2] in(state,'any','anytarget')]
    last=[-10**9]*len(rows); t=0; busy=0; cnt=collections.Counter()
    while t<T:
        if t>=busy:
            for k,(n,sid,rate,cast,dl,c,cv) in enumerate(rows):
                if t-last[k]<dl or c not in NOEV: continue
                if c=='myhpltmaxrate' and hp>int(cv or 0): continue
                if c in('slavele','slavelt'): 
                    if dl==0 or t-last[k]<60000: continue
                if random.random()*10000>=rate: continue
                last[k]=t; cnt[n]+=1; busy=t+cast; break
        t+=step
    return cnt
print('id name aDelay  attack skills/min now -> gated(1s) | top skills now; chase now->gated')
for i in M:
    p=mv[i]; ad=max(200,int(p[27])); sp=int(p[26])
    a=sim(i,'attack',ad,0); g=sim(i,'attack',ad*-(-2000//ad),0); c=sim(i,'chase',sp*5,0); cg=sim(i,'chase',sp*5*-(-2000//(sp*5)),0)
    s=lambda c:sum(c.values())/10
    print(f"{i} {p[2][:20]:20} {ad:5} atk {s(a):5.1f} -> {s(g):5.1f} | {', '.join(f'{n[3:] if n[2:3]==chr(95) else n} {v/10:g}' for n,v in a.most_common(4))} || chase {s(c):5.1f} -> {s(cg):5.1f} | {', '.join(f'{n} {v/10:g}' for n,v in c.most_common(2))}")
print('\nDAMAGE lv*100% of atk2 >= 25000')
NP=set('BLOODDRAIN ACIDBREATH DARKNESSBREATH FIREBREATH ICEBREATH THUNDERBREATH HELLJUDGEMENT PULSESTRIKE FIREATTACK WINDATTACK POISONATTACK HOLYATTACK DARKNESSATTACK UNDEADATTACK TELEKINESISATTACK WATERATTACK GROUNDATTACK'.split())
for i in M:
    p=mv[i]; a2=int(p[11]); seen=set()
    for x in O[i]:
        n=x[1].split('@')[1]; lv=int(x[4]); d=None
        if n[4:] in NP: d=a2*lv
        if n=='LK_SPIRALPIERCE': d=int(a2*.8*(1+.5*lv)*5)
        if n=='NPC_DARKBREATH' : d=None
        if d and d>=25000 and (n,lv) not in seen: seen.add((n,lv)); print(i,p[2],n,'lv',lv,d,'target',x[9],f"{int(x[5])/100:g}% dl {x[7]}",'rA lv',sorted({y[4] for y in R[i] if y[3]==x[3]}))
