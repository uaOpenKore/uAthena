#!/usr/bin/env python3
"""db/mob_oldclient.txt: for every monster the original uaRO.exe cannot draw (its Aegis name is not in the exe's
monster name table), the classic monster that looks most alike to a client without the renewal sprites.
  G_<X> (summoned/guardian copy) -> <X> when the exe knows <X>
  otherwise -> a known monster with the same race, element and size (else race+element, else race), the same
  boss/normal kind, the nearest level.
  hand-picked overrides first (OVR)."""
import re, sys
DB, EXE = sys.argv[1], sys.argv[2]  # usage: gen_mob_oldclient.py <server db dir> <uaRO.exe>
OVR = {
    **{i: 1324 for i in range(1938, 1947)},   # WoE SE treasure chests -> the classic Treasure Chest
    1978: 1365,                               # Hell Apocalips -> Apocalypse (schg_dun01)
}
NATIVE = {1785}  # drawn by uaRO.exe itself though its Aegis name is not in the table (Atroce, S. 04.12)
b = open(EXE, "rb").read()
exe = set(s.decode() for s in re.findall(rb"(?<=\x00)([A-Z][A-Z0-9_]{1,30})(?=\x00)", b))
mobs = {}
for f in ("mob_db.txt", "mob_db2.txt"):
    for l in open("%s/%s" % (DB, f), encoding="latin-1"):
        p = l.strip().split(",")
        if len(p) < 26 or not p[0].isdigit(): continue
        i = int(p[0])
        mobs[i] = dict(id=i, aegis=p[1], name=p[2], lv=int(p[4] or 0), size=int(p[22] or 0), race=int(p[23] or 0),
                       ele=int(p[24] or 0) % 10, boss=bool(int(p[25], 16) & 0x20) if p[25] else False)
known = {i: m for i, m in mobs.items() if 1001 <= i <= 1700 or (m["aegis"] in exe and i < 4000)}  # 1001-1700: the classic table
by_aegis = {m["aegis"]: i for i, m in known.items()}
by_name = {}
for i, m in sorted(known.items()): by_name.setdefault(m["name"].lower(), i)
def pick(m):
    for keys in (("race", "ele", "size", "boss"), ("race", "ele", "boss"), ("race", "boss"), ("race",)):
        c = [k for k in known.values() if all(k[x] == m[x] for x in keys)]
        if c: return min(c, key=lambda k: (abs(k["lv"] - m["lv"]), k["id"]))["id"]
    return 1002
def part(m):
    """A known monster whose whole name starts or ends this one (Cobalt Mineral -> Mineral, Banshee Master -> Banshee)."""
    w = m["name"].lower().split()
    best = None
    for k in range(len(w) - 1, 0, -1):
        for cand in (" ".join(w[-k:]), " ".join(w[:k])):
            if cand in by_name and len(cand) >= 3 and (best is None or len(cand) > len(best)): best = cand
    return by_name[best] if best else 0
out = []
for i in sorted(mobs):
    m = mobs[i]
    if i in known or i in NATIVE or i < 1001 or i >= 4000: continue
    if i in OVR: t, why = OVR[i], "hand-picked"
    elif m["aegis"].startswith("G_") and m["aegis"][2:] in by_aegis: t, why = by_aegis[m["aegis"][2:]], "same monster"
    elif "treasure" in m["name"].lower(): t, why = 1324, "a treasure chest"
    elif m["name"].lower() in by_name: t, why = by_name[m["name"].lower()], "same name"
    elif part(m): t, why = part(m), "name part"
    else: t, why = pick(m), "alike"
    out.append("%d,%d\t// %s -> %s (%s)" % (i, t, m["name"], mobs[t]["name"], why))
hdr = """// [moblook] mob_id,look_id: the look a client without the renewal sprites (the original uaRO.exe, the HD client
// built on it) gets for a monster it cannot draw; BornRok / uOK210 get the real one. Generated (
// tools/gen_mob_oldclient.py db <uaRO.exe>): every monster above 1700 whose Aegis name is not in uaRO.exe's monster name table -> the same monster
// for a G_ copy or the same name, else a known one of the same race / element / size / boss kind and nearest level.
// S. 2026-12-03: WoE SE chests showed as monsters; Dewata field monsters all drew as one Priest.
"""
open("%s/mob_oldclient.txt" % DB, "w", newline="").write(hdr + "\n".join(out) + "\n")
print(len(out), "entries;", len(known), "monsters the exe knows")
