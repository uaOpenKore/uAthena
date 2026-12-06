#!/usr/bin/env python3
"""Renewal-backport mob exp (06.12): killing a Rafflesia Alnoldi (2151, RE BaseExp 912) must give ~912 x base rate,
not 8. One-shots it with Fire Bolt + test armor 29994 (bMatk 30000). Prints the SP_BASEEXP (1) delta. Usage: renexp_e2e.py <PacketTable.cpp>"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths, use_skill, FIRE_BOLT
L = load_lengths(sys.argv[1])
s = rostub.Session("e2etesta", "e2epass1"); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3)
for cmd in ("@alive", "@killmonster2", "@job 2", "@lvup 50", "@allskill", "@int 99", "@dex 99", "@heal"):
    chat(sock, cmd); st.drain(0.8)
chat(sock, "@item 29994 1"); idx = None
for pid, p in st.packets(2):
    if pid in (0xA0, 0x2D4) and struct.unpack_from("<H", p, 6)[0] == 29994: idx = struct.unpack_from("<H", p, 2)[0]
sock.sendall(struct.pack("<HHH", 0xA9, idx, 16)); st.drain(1.5)
def kill():
    chat(sock, "@monster 2151 1"); mob = None
    for pid, p in st.packets(4):
        if pid == 0x7C and mob is None: mob = struct.unpack_from("<I", p, 2)[0]
    got = None
    for _ in range(3):
        chat(sock, "@heal"); st.drain(0.3)
        use_skill(sock, FIRE_BOLT, mob)
        dead = False
        for pid, p in st.packets(3):
            if pid == 0xB1 and struct.unpack_from("<H", p, 2)[0] == 1: got = struct.unpack_from("<I", p, 4)[0]
            if pid == 0x80 and struct.unpack_from("<I", p, 2)[0] == mob and p[6] == 1: dead = True
        if dead: break
    return got
e1 = kill(); e2 = kill()
print("exp after kill 1", e1, "after kill 2", e2, "gain per Alnoldi", (e2 - e1) if e1 and e2 else None)
sock.sendall(struct.pack("<HH", 0xAB, idx)); st.drain(1); s.quit_game()
