#!/usr/bin/env python3
"""jumpkick_e2e.py <run-dir> <PacketTable.cpp>: Flying Side Kick (TK_JUMPKICK 421) from clients that target it
directly (07.12 player report: "can't cast on BornRok and OpenKore").
skill_db has it as a self skill (inf 4): the old client casts it on itself, the server answers ZC_AUTORUN_SKILL
0x147 (inf = attack) and the client then picks the target. OpenKore / BornRok send it on the monster at once.
 1 direct cast on a monster (OpenKore): damage packet 0x1de for 421
 2 self cast (old client flow): 0x147 for 421 with the attack inf, then the cast on the monster hits"""
import os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths, use_skill
RUN, L = sys.argv[1], load_lengths(sys.argv[2])
res = []
def check(n, c, d=""):
    res.append(c); print("%s  %s  %s" % ("ok  " if c else "FAIL", n, d), flush=True)
s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); s.map_enter()
st = Stream(s.map_sock, L); s.map_sock.sendall(struct.pack('<H', 0x7D)); st.drain(2)
for cmd in ("@job 4046", "@lvup 80", "@allskill", "@heal"):
    chat(s.map_sock, cmd); st.drain(0.8)
me = s.aid
def spawn():
    chat(s.map_sock, "@monster 1284 1")
    for pid, p in st.packets(6):
        if pid == 0x7C and struct.unpack_from("<H", p, 20)[0] == 1284:
            m = struct.unpack_from("<I", p, 2)[0]; st.drain(0.5); return m
    raise RuntimeError("no spawn")
def watch(sec, mob):
    hit, auto, fail = None, [], None
    for pid, p in st.packets(sec):
        if pid == 0x1DE:
            sid, src, dst = struct.unpack_from("<HII", p, 2)
            if sid == 421 and dst == mob: hit = struct.unpack_from("<i", p, 24)[0]
        elif pid == 0x147: auto.append(struct.unpack_from("<HH", p, 2))
        elif pid == 0x110 and struct.unpack_from("<H", p, 2)[0] == 421: fail = p[9]
    return hit, auto, fail
mob = spawn()
use_skill(s.map_sock, 421, mob)
hit, auto, fail = watch(2.5, mob)
check("1 direct cast on the monster hits", hit is not None, "dmg=%s autorun=%s fail=%s" % (hit, auto, fail))
st.drain(2)
use_skill(s.map_sock, 421, me)
hit, auto, fail = watch(1.5, mob)
check("2a self cast -> 0x147 for 421 with the attack inf (once, no ping-pong)", auto == [(421, 1)], "%s" % (auto,))
use_skill(s.map_sock, 421, mob)
hit, auto, fail = watch(2.5, mob)
check("2b then the cast on the monster hits", hit is not None, "dmg=%s autorun=%s fail=%s" % (hit, auto, fail))
# 3 Asura Strike (271, inf attack) on the monster at once, outside a combo: it used to get a 0x147 first
st.drain(3)
for cmd in ("@job 15", "@allskill", "@spiritball 5", "@heal"):
    chat(s.map_sock, cmd); st.drain(0.8)
use_skill(s.map_sock, 270, me); st.drain(2)  # Fury: Asura needs it outside a combo
chat(s.map_sock, "@spiritball 5"); st.drain(0.8)
mob = spawn()
use_skill(s.map_sock, 271, mob)
hit, auto = None, []
for pid, p in st.packets(8):
    if pid == 0x1DE:
        sid, src, dst = struct.unpack_from("<HII", p, 2)
        if sid == 271 and dst == mob: hit = struct.unpack_from("<i", p, 24)[0]
    elif pid == 0x147: auto.append(struct.unpack_from("<HH", p, 2))
    elif pid == 0x110: auto.append(("fail", struct.unpack_from("<H", p, 2)[0], p[8], p[9]))
check("3 Asura Strike on the monster at once hits", hit is not None, "dmg=%s autorun=%s" % (hit, auto))
s.quit_game(wait=1)
print("ALL OK" if all(res) else "SOME FAILED")
