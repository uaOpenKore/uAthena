#!/usr/bin/env python3
"""hdore_e2e.py <run dir>: HD Oridecon on a missed Oridecon drop (S. 17.12 «если не орик, то тогда вероятность ХД»).
The run dir's db gives Poring Oridecon (984) at 50% (in place of Jellopy) and drops.conf hd_ore_drop_div: 1, so a
missed Oridecon rolls HD Oridecon (6240) at 50%: about 50% Oridecon, 25% HD, 25% nothing.
 1 Oridecon drops about half the time
 2 HD Oridecon drops too, about a quarter
   (were HD rolled on its own, not only on a miss, it would be about half: check 2 tells them apart)
Setup: a run dir (runners/mkrun_main.sh) whose db/mob_db.txt has Poring (1002) 909,7000 -> 984,5000 and
conf/battle/drops.conf hd_ore_drop_div: 1; account e2etesta GM 99."""
import os, struct, sys, subprocess
SP = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, SP)
import rostub  # noqa: E402
from elemark_e2e import Stream, chat, load_lengths  # noqa: E402
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s  %s" % ("ok  " if c else "FAIL", n, d), flush=True); ok = ok and c
L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3)
chat(sock, "@killmonster2"); st.drain(1)
N = 400
ore = hd = 0
spots = {}
for rnd in range(N // 50):
    chat(sock, "@monster 1002 50"); st.drain(3)
    chat(sock, "@killmonster"); 
    for pid, p in st.packets(4):
        if pid in (0x9E, 0x84B):
            nid = struct.unpack_from("<H", p, 6)[0]
            x, y = struct.unpack_from("<HH", p, 9 if pid == 0x9E else 11)
            spots.setdefault((rnd, x, y), []).append(nid)
            if nid == 984: ore += 1
            if nid == 6240: hd += 1
    chat(sock, "@cleanmap"); st.drain(1)
check("1 Oridecon about half (%d of %d)" % (ore, N), 0.35 * N <= ore <= 0.65 * N)
check("2 HD Oridecon about a quarter (%d of %d)" % (hd, N), 0.12 * N <= hd <= 0.38 * N)
sys.exit(0 if ok else 1)
