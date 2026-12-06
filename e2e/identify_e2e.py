#!/usr/bin/env python3
"""MC_IDENTIFY e2e (S. 06.12 'Item Appraisal unusable'): merchant casts skill 40 on self with an unidentified item
-> 0x177 list; 0x178 pick -> 0x179 ok and the item becomes identified. Usage: identify_e2e.py <PacketTable.cpp>"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths, use_skill
L = load_lengths(sys.argv[1])
s = rostub.Session("e2etesta", "e2epass1"); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3)
for cmd in ("@alive", "@job 5", "@lvup 50", "@joblvup 50", "@allskill", "@heal", "@clearinventory"):
    chat(sock, cmd); st.drain(0.8)
use_skill(sock, 40, s.aid)
msg = [bytes(p[4:]).split(b"\0")[0] for pid, p in st.packets(3) if pid == 0x8E]
print("no item -> messages:", msg)
noitem_ok = any(b"no unidentified" in m for m in msg)
chat(sock, "@item2 1101 1 0 0 0 0 0 0 0"); st.drain(1)
use_skill(sock, 40, s.aid)
got = None
for pid, p in st.packets(3):
    if pid == 0x177: got = [struct.unpack_from("<H", p, 4 + 2 * i)[0] for i in range((len(p) - 4) // 2)]
    if pid == 0x110: print("skill fail", p.hex())
print("0x177 list:", got)
ok = False
if got:
    sock.sendall(struct.pack("<HH", 0x178, got[0]))
    for pid, p in st.packets(3):
        if pid == 0x179: print("0x179", p.hex()); ok = p[4] == 0
print("ALL OK" if ok and noitem_ok else "FAILED")
s.quit_game()
