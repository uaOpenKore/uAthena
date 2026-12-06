#!/usr/bin/env python3
"""Eden gear (06.12): backported items with an empty Upper/Gender column could not be worn by anyone.
A Lv.80 char gets Paradise Uniform IV (15031) and Eden Team Boots IV (2473) and must wear both (0xaa ok=1).
Usage: edengear_e2e.py <PacketTable.cpp>"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths
L = load_lengths(sys.argv[1])
s = rostub.Session("e2etesta", "e2epass1"); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3)
for cmd in ("@alive", "@job 1", "@lvup 80"):
    chat(sock, cmd); st.drain(0.8)
ok = True
for nid, loc in ((15031, 16), (2473, 64)):
    chat(sock, "@item %d 1" % nid); idx = None
    for pid, p in st.packets(2):
        if pid in (0xA0, 0x2D4) and struct.unpack_from("<H", p, 6)[0] == nid: idx = struct.unpack_from("<H", p, 2)[0]
    sock.sendall(struct.pack("<HHH", 0xA9, idx, loc)); res = None
    for pid, p in st.packets(2):
        if pid == 0xAA and struct.unpack_from("<H", p, 2)[0] == idx: res = p[6]
    print("%d equip result %s" % (nid, res)); ok &= res == 1
    sock.sendall(struct.pack("<HH", 0xAB, idx)); st.drain(1)
print("ALL OK" if ok else "SOME FAILED"); s.quit_game()
