# npcaudit.py (run from a server checkout): visible NPCs with no walkable cell within 8
import re,os,struct
G='/GRF/data/'
cache={}
def cell(m,x,y):
    if m not in cache:
        p=G+m+'.gat'
        if os.path.exists(p):
            d=open(p,'rb').read(); w,h=struct.unpack_from('<ii',d,6); cache[m]=(d,w,h)
        else: cache[m]=None
    c=cache[m]
    if c is None: return None
    d,w,h=c
    if not(0<=x<w and 0<=y<h): return -1
    return struct.unpack_from('<i',d,14+(x+y*w)*20+16)[0]
seen=set(); files=[]
def conf(p):
    if p in seen or not os.path.exists(p): return
    seen.add(p)
    for l in open(p,encoding='latin-1'):
        m=re.match(r'\s*(npc|import)\s*:\s*(\S+)',l)
        if m: (conf if m.group(1)=='import' else files.append)(m.group(2))
conf('npc/scripts_main.conf')
bad=[]
for f in files:
    if not os.path.exists(f): continue
    for i,l in enumerate(open(f,encoding='latin-1'),1):
        t=l.rstrip('\n').split('\t')
        if len(t)<4 or not (t[1] in ('script','shop','cashshop') or t[1].startswith('duplicate(')): continue
        a=t[0].split(',')
        if len(a)<3 or a[0]=='-': continue
        spr=t[3].split(',')[0].strip()
        if spr in ('-1','111','139','HIDDEN_NPC','HIDDEN_WARP_NPC','WARPNPC','1_SHADOW_NPC'): continue
        try: m,x,y=a[0].replace('.gat',''),int(a[1]),int(a[2])
        except ValueError: continue
        if cell(m,x,y) is None: continue
        r=next((r for r in range(0,16) if any(cell(m,x+dx,y+dy) in (0,3) for dx in range(-r,r+1) for dy in range(-r,r+1))),99)
        if r>=8: bad.append((f,i,m,x,y,t[2]+' (walkable %s cells away)'%('none within 15' if r==99 else r)))
print(len(bad))
for b in bad: print('%s:%d %s %d,%d %s'%b)
