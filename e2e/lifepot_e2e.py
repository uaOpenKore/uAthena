#!/usr/bin/env python3
"""New item states act: Small / Medium Life Potion restore HP over time.
Usage: lifepot_e2e.py <PacketTable.cpp>  (stand of items23_e2e.py)"""
import os, struct, sys, time
sys.path.insert(0, os.environ.get("E2E_TOOLS", os.path.dirname(os.path.abspath(__file__))))
import rostub
from elemark_e2e import Stream, chat, load_lengths
L = load_lengths(sys.argv[1])
s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3); hp = [0]; mx = [0]
def run(t, log=None):
    inv = None; t0 = time.time()
    for pid, p in st.packets(t):
        if pid == 0xB0:
            a, v = struct.unpack_from("<HI", p, 2)
            if a == 5:
                if log is not None: log.append((round(time.time() - t0, 1), v - hp[0]))
                hp[0] = v
            if a == 6: mx[0] = v
        if pid in (0xA0, 0x2D4): inv = struct.unpack_from("<H", p, 2)[0]
        if pid == 0x8A and struct.unpack_from("<I", p, 6)[0] == s.aid: print("hit")
    return inv
def use(nid):
    chat(sock, "@item %d 1" % nid); i = run(0.6)
    sock.sendall(struct.pack("<H", 0x9F) + b"\0\0" + struct.pack("<H", i) + b"\0" * 4 + struct.pack("<I", s.aid))
for x in ("@alive", "@itemreset", "@vit -300", "@heal"): chat(sock, x); run(0.5)
ok = True
def heal(nid=501):
    chat(sock, "@heal -5000"); run(0.8); l = []; use(nid); run(1, l); return l
a = heal(12196); print("Filling Rice Cake (50 %):", a)
for nid, name, every, pct in ((14534, "Small Life Potion", 5, 5), (14535, "Medium Life Potion", 4, 7)):
    chat(sock, "@alive"); run(.5); chat(sock, "@heal"); run(.5); chat(sock, "@heal -8000"); run(1); print("start HP", hp[0]); use(nid); l = []; run(every * 3 + 1.5, l)
    big = [x for x in l if x[1] > 300]; print(name, "HP changes", l, "max", mx[0]); ok &= len(big) >= 2
print("ALL OK" if ok else "SOME FAILED"); chat(sock, "@heal"); run(.5); s.quit_game()
