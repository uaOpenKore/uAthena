# warpaudit.py (run from a server checkout): every warp target of the loaded scripts on /GRF/data .gat
import re,os,struct,sys
G='/GRF/data/'
cache={}
def cell(m,x,y):
    if m not in cache:
        p=G+m+'.gat'
        cache[m]=open(p,'rb').read() if os.path.exists(p) else None
    d=cache[m]
    if d is None: return None
    w,h=struct.unpack_from('<ii',d,6)
    if not(0<=x<w and 0<=y<h): return -1
    return struct.unpack_from('<i',d,14+(x+y*w)*20+16)[0]
seen=set(); files=[]
def conf(p):
    if p in seen or not os.path.exists(p): return
    seen.add(p)
    for l in open(p,encoding='latin-1'):
        m=re.match(r'\s*(npc|import)\s*:\s*(\S+)',l)
        if m:
            if m.group(1)=='import': conf(m.group(2))
            else: files.append(m.group(2))
conf('npc/scripts_main.conf')
def num(s): return int(re.match(r'\s*(\d+)',s).group(1))
bad=[];nomap=set()
for f in files:
    if not os.path.exists(f): continue
    for i,l in enumerate(open(f,encoding='latin-1'),1):
        if l.lstrip().startswith('//'): continue
        for m in re.finditer(r'\bwarp\s*\(?\s*"([a-z0-9_@]+)"\s*,\s*(\d+)\s*,\s*(\d+)',l):
            mp,x,y=m.group(1),int(m.group(2)),int(m.group(3))
            c=cell(mp,x,y)
            if c is None: nomap.add(mp); continue
            if c not in (0,3): bad.append((f,i,mp,x,y,c))
        p=l.rstrip('\n').split('\t')
        if len(p)>=4 and p[1]=='warp':
            a=p[3].split(',')
            if len(a)>=5:
                try: mp=a[2].replace('.gat','').strip(); x,y=num(a[3]),num(a[4])
                except Exception: continue
                c=cell(mp,x,y)
                if c is None: nomap.add(mp); continue
                if c not in (0,3): bad.append((f,i,mp,x,y,c))
print(len(files),'files',len(bad),'bad; maps without gat:',len(nomap),sorted(nomap)[:40])
for b in bad: print('%s:%d %s %d,%d type %d'%b)
