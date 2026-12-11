#!/usr/bin/env python3
"""bossnia_landing_test.py <uAthena checkout> [GRF data dir, default /GRF/data]: the Bossnia Staff must not land a
player on the exit portal (S. 2026-12-11, player report: "you get thrown back to Prontera up to 10 times in a row").
clif.c LoadEndAck fires npc_touch_areanpc when the player appears on an NPC cell, so a landing cell inside the
warp's touch area sends the player straight back (and the 5,000z are gone).
 1 every zeny-path landing cell is outside every bossnia exit warp's touch area
 2 every landing cell is walkable in bossnia_01-04 .gat"""
import os, re, struct, sys
src = open(os.path.join(sys.argv[1], "npc", "backport", "events", "bossnia.txt")).read()
grf = sys.argv[2] if len(sys.argv) > 2 else "/GRF/data"
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
m = re.search(r'warp "bossnia_0"\+\.@i,rand\((\d+),(\d+)\),rand\((\d+),(\d+)\);', src)
check("zeny-path landing found", m is not None)
if m:
    x0, x1, y0, y1 = map(int, m.groups())
    cells = [(x, y) for x in range(x0, x1 + 1) for y in range(y0, y1 + 1)]
    warps = [(mp, int(x), int(y), int(sx), int(sy)) for mp, x, y, sx, sy in
             re.findall(r'^(bossnia_0\d),(\d+),(\d+),\d+\twarp\t\S+\t(\d+),(\d+),', src, re.M)]
    check("four exit warps found", len(warps) == 4, warps)
    bad = [(w[0], c) for w in warps for c in cells if abs(c[0] - w[1]) <= w[3] and abs(c[1] - w[2]) <= w[4]]
    check("1 landing cells outside the exit warp", not bad, bad[:5])
    blocked = []
    for n in (1, 2, 3, 4):
        p = os.path.join(grf, "bossnia_0%d.gat" % n)
        if not os.path.exists(p):
            print("skip  bossnia_0%d.gat not in %s" % (n, grf)); continue
        d = open(p, "rb").read(); w = struct.unpack_from("<i", d, 6)[0]
        blocked += [(n, c) for c in cells if struct.unpack_from("<i", d, 14 + (c[1] * w + c[0]) * 20 + 16)[0] not in (0, 3)]
    check("2 landing cells walkable", not blocked, blocked[:5])
sys.exit(0 if ok else 1)
