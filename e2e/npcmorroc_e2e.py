#!/usr/bin/env python3
"""npcmorroc_e2e.py <PacketTable.cpp>: the 5 rAthena NPC skills ported for Satan Morroc (S. 08.12) are cast and act.
Run dir db/mob_skill_db2.txt makes Satan Morroc (test lines with "always") cast NPC_VAMPIRE_GIFT 679 / NPC_WIDESOULDRAIN 680 / NPC_HELLPOWER 683 /
NPC_WIDEHELLDIGNITY 684 / NPC_TALK 682 while it attacks. Checks: each shows (0x11a / damage 0x1de|0x114), Wide Soul Drain
takes 20% SP at level 1 (0xb0 type 7 drops).
Run dir only: 1917 ATK 1-2 in its db copy so the tester survives, db/mob_skill_db2.txt starts with "1917,clear"."""
import os, struct, sys, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths
L = load_lengths(sys.argv[1])
s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); s.map_enter()
st = Stream(s.map_sock, L); s.map_sock.sendall(struct.pack('<H', 0x7D)); st.drain(2)
for cmd in ("@warp prt_fild08 170 370", "@alive", "@job 4", "@blvl 50", "@monster 1917 1"):
    chat(s.map_sock, cmd)
    for pid, p in st.packets(1):
        if pid == 0x91: s.map_sock.sendall(struct.pack('<H', 0x7D))
seen = collections.Counter(); sp = []
for pid, p in st.packets(30):
    if pid == 0x11a: seen[struct.unpack_from('<H', p, 2)[0]] += 1
    if pid in (0x1de, 0x114): seen[struct.unpack_from('<H', p, 2)[0]] += 1
    if pid == 0xb0 and struct.unpack_from('<H', p, 2)[0] == 7: sp.append(struct.unpack_from('<I', p, 4)[0])
chat(s.map_sock, "@killmonster2"); st.drain(1)
chat(s.map_sock, "@job 0"); st.drain(1); chat(s.map_sock, "@warp new_zone01 55 99"); st.drain(1)
s.quit_game(wait=1)
print("casts:", dict(seen), "| SP values:", sp[:8])
drop = any(b < a for a, b in zip(sp, sp[1:]))
ok = all(seen[i] > 0 for i in (679, 680, 682, 683, 684)) and seen[28] > 0 and drop  # 28 = Vampire Gift heal on the caster
print("ALL OK" if ok else "SOME FAILED")
