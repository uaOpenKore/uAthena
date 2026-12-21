#!/usr/bin/env python3
"""OpenKore tables/portals.txt for this server (S. 2026-12-20: players' bots could not route to some maps).

Usage: python3 tools/gen_portals.py <uAthena root> <openkore portals.txt> <out portals.txt>

The plain warps are this server's own: every `warp` / `warp2` (and their `duplicate`s) in the NPC scripts the map-server
loads (npc/scripts_main.conf and its imports, `delnpc` honoured). OpenKore's NPC-talk portals (lines with conversation
steps: ship captains, airship staff) are kept from its table when both maps exist here, as the server has no plain
data for them; so are its plain ones with no warp of ours within 3 cells (scripts' OnTouch warps); the rest are ours."""
import os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gen_kafra_portals import KAFRA_LINE, kafra_portals

root, okp, out = sys.argv[1:4]

def read(p):
    with open(os.path.join(root, p), 'rb') as f:
        return f.read().decode('cp1251', errors='replace')

loaded, seen = [], set()
def conf(p):
    if p in seen or not os.path.exists(os.path.join(root, p)):
        return
    seen.add(p)
    for line in read(p).splitlines():
        line = line.split('//')[0].strip()
        m = re.match(r'(npc|import|delnpc)\s*:\s*(\S+)', line)
        if not m:
            continue
        k, v = m.groups()
        if k == 'import':
            conf(v)
        elif k == 'npc' and v not in loaded:
            loaded.append(v)
        elif k == 'delnpc' and v in loaded:
            loaded.remove(v)
conf('npc/scripts_main.conf')

# maps the server knows
maps = set()
for line in read('conf/maps_athena.conf').splitlines():
    m = re.match(r'\s*map\s*:\s*(\S+)', line)
    if m:
        maps.add(m.group(1).lower().removesuffix('.gat'))

WARP = re.compile(r'^([\w@-]+),(\d+),(\d+)(?:,\d+)?\t+(warp2?)\t+([^\t]+)\t+(\d+),(\d+),([\w@-]+),(\d+),(\d+)', re.M)
DUP = re.compile(r'^([\w@-]+),(\d+),(\d+)(?:,\d+)?\t+duplicate\(([^)]*)\)\t+([^\t]+)\t+(\d+),(\d+)\s*$', re.M)
warps = {}       # name -> (dest, dx, dy)
lines = set()
dups = []
for p in loaded:
    if not os.path.exists(os.path.join(root, p)):
        continue
    t = read(p)
    t = re.sub(r'/\*.*?\*/', '', t, flags=re.S)
    t = re.sub(r'//[^\n]*', '', t)
    for m in WARP.finditer(t):
        sm, x, y, _, name, _, _, dm, dx, dy = m.groups()
        warps[name.strip()] = (dm, dx, dy)
        lines.add((sm.lower(), int(x), int(y), dm.lower(), int(dx), int(dy)))
    dups += DUP.findall(t)
for sm, x, y, src, name, sx, sy in dups:
    if src.strip() in warps:
        dm, dx, dy = warps[src.strip()]
        lines.add((sm.lower(), int(x), int(y), dm.lower(), int(dx), int(dy)))
lines = {l for l in lines if l[0] in maps and l[3] in maps}

npc, kept = [], []
near = {}
for l in lines:
    near.setdefault(l[0], []).append((l[1], l[2]))
with open(okp, encoding='latin-1') as f:
    for raw in f:
        s = raw.rstrip('\n')
        p = s.split()
        if len(p) < 6 or s.startswith('#') or p[0].lower() not in maps or p[3].lower() not in maps:
            continue
        if len(p) > 6:
            if not KAFRA_LINE.match(s):  # OpenKore's Kafra rows: ours below instead
                npc.append(s)
            continue
        # a plain one with no warp of ours within 3 cells: a script's OnTouch warp (airships, castles, towers) the
        # scan above cannot see -- kept; one by a warp of ours is replaced by ours
        x, y = int(p[1]), int(p[2])
        if not any(abs(x - a) <= 3 and abs(y - b) <= 3 for a, b in near.get(p[0].lower(), [])):
            kept.append(s)

kaf, problems = kafra_portals(root)
kaf = [k for k in kaf if k.split()[0] in maps and k.split()[3] in maps]
for pr in problems:
    print('kafra: ' + pr)

with open(out, 'w', encoding='latin-1', newline='\n') as f:
    f.write('#format: <source coordinate><destination coordinate>[zenny cost][conversation sequence]\n')
    for l in sorted(lines):
        f.write('%s %d %d %s %d %d\n' % l)
    for s in sorted(set(kept)):
        f.write(s + '\n')
    for s in sorted(set(npc)):
        f.write(s + '\n')
    for s in sorted(set(kaf)):
        f.write(s + '\n')
print(len(lines), 'warps,', len(kept), 'other plain ones and', len(npc), 'NPC portals kept from OpenKore,', len(kaf),
      'Kafra teleports of ours,', len(maps), 'maps')
