#!/usr/bin/env python3
"""Eden Tutorial Instructor (moc_para01 34,178, TutorialVer2) restored 07.12 with getmercinfo: a Novice clicks it
and gets the dialog. Usage: edentut_e2e.py <PacketTable.cpp>"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths
L = load_lengths(sys.argv[1])
s = rostub.Session("e2etesta", "e2epass1"); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3)
for cmd in ("@alive", "@job 0"):
    chat(sock, cmd); st.drain(1)
chat(sock, "@warp moc_para01 34 175")
npc = None
for pid, p in st.packets(3):
    if pid == 0x91: sock.sendall(struct.pack("<H", 0x7D)); print("at", struct.unpack_from("<HH", p, 18))
    if pid == 0x78 and len(p) >= 49:
        x = (p[46] << 2) | (p[47] >> 6); y = ((p[47] & 0x3F) << 4) | (p[48] >> 4)
        if abs(x-34)<6 and abs(y-178)<6: print("npc", struct.unpack_from("<H",p,14)[0], x, y)
        if (x, y) == (34, 178): npc = struct.unpack_from('<I', p, 2)[0]
print("instructor id", npc)
text = []
if npc:
    sock.sendall(struct.pack('<HIB', 0x90, npc, 1))
    for pid, p in st.packets(3):
        if pid == 0xB4: text.append(p[8:].split(b'\0')[0].decode('latin-1'))
        if pid == 0xB7: text.append('MENU ' + p[8:].split(b'\0')[0].decode('latin-1'))
for t in text[:8]: print('  ', t)
print("ALL OK" if text else "SOME FAILED")
chat(sock, "@job 1"); st.drain(1); chat(sock, "@warp new_zone01 55 99"); st.drain(1); s.quit_game()
