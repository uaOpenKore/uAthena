#!/usr/bin/env python3
"""Vanberk Card autobonus (bCritical +100 for 5s) e2e. Test armor 29996 in run db = Vanberk script with
rate 1000 (always). Watches SP_CRITICAL (0xb0 type 49) and crit hits (0x8a type 10). Usage: vanberk_e2e.py <PacketTable.cpp>"""
import os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, Fight, chat, load_lengths
L = load_lengths(sys.argv[1])
s = rostub.Session("e2etesta", "e2epass1"); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3)
for cmd in ("@alive", "@killmonster2", "@job 1", "@lvup 80", "@luk -300", "@luk 1", "@str 80", "@heal"):
    chat(sock, cmd); st.drain(0.8)
chat(sock, "@item 29996 1"); idx = None
for pid, p in st.packets(2):
    if pid in (0xA0, 0x2D4) and struct.unpack_from("<H", p, 6)[0] == 29996: idx = struct.unpack_from("<H", p, 2)[0]
crit0 = None
sock.sendall(struct.pack("<HHH", 0xA9, idx, 16))
for pid, p in st.packets(1.5):
    if pid == 0xB0 and struct.unpack_from("<H", p, 2)[0] == 49: crit0 = struct.unpack_from("<I", p, 4)[0]
print("CRI equipped, before any hit:", crit0)
f = Fight(st, sock); mob = f.spawn()
t0 = time.time(); log = []; crits = hits = 0
sock.sendall(struct.pack("<H", 0x190) + b"\0" * 3 + struct.pack("<I", mob) + b"\0" * 9 + b"\x07")
for pid, p in st.packets(4):
    if pid == 0xB0 and struct.unpack_from("<H", p, 2)[0] == 49: log.append((round(time.time() - t0, 1), struct.unpack_from("<I", p, 4)[0]))
    elif pid == 0x8A and struct.unpack_from("<I", p, 6)[0] == mob:
        hits += 1; crits += p[26] == 10
sock.sendall(struct.pack("<H", 0x118)); chat(sock, "@killmonster2")
for pid, p in st.packets(7):
    if pid == 0xB0 and struct.unpack_from("<H", p, 2)[0] == 49: log.append((round(time.time() - t0, 1), struct.unpack_from("<I", p, 4)[0]))
print("CRI updates (s, value):", log); print("hits %d crits %d" % (hits, crits))
ok = log and max(v for _, v in log) >= (crit0 or 0) + 100 and log[-1][1] == crit0 and crits >= hits - 1
print("ALL OK" if ok else "SOME FAILED")
sock.sendall(struct.pack("<HH", 0xAB, idx)); st.drain(1); s.quit_game()
