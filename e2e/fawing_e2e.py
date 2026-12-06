#!/usr/bin/env python3
"""Merry Badger (moc_para01 13,22) sells the Fallen Angel Wing 2589 for 30 Eden Merit Badges 6495 (S. 07.12).
Usage: fawing_e2e.py <PacketTable.cpp>"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths
L = load_lengths(sys.argv[1])
s = rostub.Session("e2etesta", "e2epass1"); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3)
inv = {}
def track(pid, p):
    if pid in (0xA0, 0x2D4):
        inv[struct.unpack_from('<H', p, 6)[0]] = inv.get(struct.unpack_from('<H', p, 6)[0], 0) + struct.unpack_from('<H', p, 4)[0]
    if pid == 0xAF:
        idx, n = struct.unpack_from('<HH', p, 2); inv.setdefault(('del', idx), 0); inv[('del', idx)] += n
for cmd in ("@alive", "@clearitem", "@item 6495 31"):
    chat(sock, cmd)
    for pid, p in st.packets(1): track(pid, p)
chat(sock, "@warp moc_para01 13 25")
npc = None
for pid, p in st.packets(3):
    if pid == 0x91: sock.sendall(struct.pack('<H', 0x7D))
    if pid == 0x78 and len(p) >= 49:
        x = (p[46] << 2) | (p[47] >> 6); y = ((p[47] & 0x3F) << 4) | (p[48] >> 4)
        if (x, y) == (13, 22): npc = struct.unpack_from('<I', p, 2)[0]
print("merry badger", npc)
choices = [5, 1]; text = []
sock.sendall(struct.pack('<HIB', 0x90, npc, 1))
done = False
for _ in range(20):
    for pid, p in st.packets(1.5):
        track(pid, p)
        if pid == 0xB4: text.append(p[8:].split(b'\0')[0].decode('latin-1'))
        elif pid == 0xB5: sock.sendall(struct.pack('<HI', 0xB9, npc))
        elif pid == 0xB7: sock.sendall(struct.pack('<HIB', 0xB8, npc, choices.pop(0) if choices else 255))
        elif pid == 0xB6: sock.sendall(struct.pack('<HI', 0x146, npc)); done = True
    if done: break
for t in text: print('  ', t)
got = inv.get(2589, 0); deleted = sum(v for kk, v in inv.items() if isinstance(kk, tuple))
print("wing", got, "badges removed", deleted)
ok = got == 1 and deleted == 30
print("ALL OK" if ok else "SOME FAILED")
chat(sock, "@clearitem"); st.drain(1); chat(sock, "@warp new_zone01 55 99"); st.drain(1); s.quit_game()
