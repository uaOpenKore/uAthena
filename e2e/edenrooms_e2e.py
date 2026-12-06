#!/usr/bin/env python3
"""Eden HQ (moc_para01) rooms: the member door #warp_2_pass (47,39, click, needs the Eden mark) must move the char to
106,14, and every room portal of npc/warps/backport/re/other/paradise.txt must work when stepped on.
Usage: edenrooms_e2e.py <PacketTable.cpp> <paradise.txt>"""
import os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths
L = load_lengths(sys.argv[1])
warps = []
for l in open(sys.argv[2], encoding='latin-1'):
    f = l.rstrip('\n').split('\t')
    if len(f) == 4 and f[1] == 'warp':
        m, x, y, _ = f[0].split(','); d = f[3].split(',')
        warps.append((f[2], int(x), int(y), d[2], int(d[3]), int(d[4])))
s = rostub.Session("e2etesta", "e2epass1"); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3)
def walk(x, y):
    sock.sendall(struct.pack("<HBBB", 0xA7, 0, 0, 0x44) + bytes([(x >> 2) & 0xFF, ((x << 6) | ((y >> 4) & 0x3F)) & 0xFF, (y << 4) & 0xFF]))
def changes(sec):
    out = []
    for pid, p in st.packets(sec):
        if pid == 0x91:
            out.append((p[2:18].split(b'\0')[0].decode(), struct.unpack_from('<HH', p, 18)))
            sock.sendall(struct.pack('<H', 0x7D))
    return out
res = []
def check(name, ok, info=''):
    res.append(ok); print('%s  %s  %s' % ('ok  ' if ok else 'FAIL', name, info))
chat(sock, '@alive'); st.drain(1)
chat(sock, '@item 6219 1'); st.drain(1)
# ---- the member door
chat(sock, '@warp moc_para01 47 37'); changes(3)
npcs = {}
chat(sock, '@refresh')
for pid, p in st.packets(3):
    if pid == 0x91: sock.sendall(struct.pack('<H', 0x7D))
    if pid == 0x78 and len(p) >= 49:
        bid = struct.unpack_from('<I', p, 2)[0]
        cls = struct.unpack_from('<H', p, 14)[0]
        x = (p[46] << 2) | (p[47] >> 6); y = ((p[47] & 0x3F) << 4) | (p[48] >> 4)
        npcs[bid] = (cls, x, y)
door = None
for bid, (cls, x, y) in npcs.items():
    if (x, y) == (47, 39): door = bid; print('  NPC at 47,39: id %d class %d' % (bid, cls))
check('door NPC #warp_2_pass is sent to the client', door is not None)
moved = []
if door:
    sock.sendall(struct.pack('<HIB', 0x90, door, 1))
    for _ in range(12):
        acted = False
        for pid, p in st.packets(1.5):
            if pid == 0xB5: sock.sendall(struct.pack('<HI', 0xB9, door)); acted = True
            elif pid == 0xB7: sock.sendall(struct.pack('<HIB', 0xB8, door, 1)); acted = True
            elif pid == 0xB6: sock.sendall(struct.pack('<HI', 0x146, door)); acted = True
            elif pid == 0x91:
                moved.append((p[2:18].split(b'\0')[0].decode(), struct.unpack_from('<HH', p, 18))); sock.sendall(struct.pack('<H', 0x7D))
        if moved or not acted: break
check('door with the Eden mark -> moc_para01 106,14', moved and moved[-1][1] == (106, 14), str(moved))
# ---- the same door walked into (the original client cannot click an invisible NPC)
chat(sock, '@warp moc_para01 44 36'); changes(2)
walk(47, 39); moved = []
for _ in range(12):
    acted = False
    for pid, p in st.packets(1.5):
        if pid == 0xB5: sock.sendall(struct.pack('<HI', 0xB9, door)); acted = True
        elif pid == 0xB7: sock.sendall(struct.pack('<HIB', 0xB8, door, 1)); acted = True
        elif pid == 0xB6: sock.sendall(struct.pack('<HI', 0x146, door)); acted = True
        elif pid == 0x91:
            moved.append(struct.unpack_from('<HH', p, 18)); sock.sendall(struct.pack('<H', 0x7D))
    if moved or not acted: break
check('door walked into -> moc_para01 106,14', moved and moved[-1] == (106, 14), str(moved))
# ---- every portal
for name, x, y, dm, dx, dy in warps:
    got = None
    for sx, sy in ((x, y - 2), (x, y + 2), (x - 2, y), (x + 2, y)):
        chat(sock, '@warp moc_para01 %d %d' % (sx, sy)); ch = changes(2)
        if not ch or ch[-1][1] != (sx, sy): continue
        walk(x, y); ch = changes(4)
        if ch: got = ch[-1]; break
    check('portal %s %d,%d -> %s %d,%d' % (name, x, y, dm, dx, dy), got is not None and got[1] == (dx, dy), str(got))
chat(sock, '@warp new_zone01 55 99'); changes(2)
s.quit_game()
print('ALL OK' if all(res) else 'SOME FAILED')
