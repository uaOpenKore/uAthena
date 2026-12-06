#!/usr/bin/env python3
"""Niflheim piano quest: nif_esc=9 must get a key at #Graveyard2 (niflheim 169,71, OnTouch). Usage: piano_e2e.py <PacketTable.cpp>"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths
L = load_lengths(sys.argv[1])
def walk(sock, x, y, pad=b"\0"*3):
    sock.sendall(struct.pack("<H", 0xA7) + pad + bytes([(x >> 2) & 0xFF, ((x << 6) | ((y >> 4) & 0x3F)) & 0xFF, (y << 4) & 0xFF]))
s = rostub.Session("e2etesta", "e2epass1"); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3)
chat(sock, "@alive"); st.drain(1)
chat(sock, "@warp niflheim 165 73")
ids = [hex(pid) for pid, p in st.packets(3)]
print("after warp:", ids[:20])
sock.sendall(struct.pack("<H", 0x7D)); st.drain(2)
walk(sock, int(os.environ.get("PX","169")), 71)
seen = []
for pid, p in st.packets(6):
    seen.append((hex(pid), bytes(p[:40])))
for x in seen: print(x[0], x[1][:24].hex())
print("DIALOG" if any(x[0] == "0xb4" for x in seen) else "NO DIALOG")
s.quit_game()
