#!/usr/bin/env python3
"""qchange_e2e.py <PacketTable.cpp>: changequest A,B on a character whose log lacks A gives it B (S. 08.12: "quest_change:
Character 37496 doesn't have quest 3051"). Test NPC testnpc/condortest.txt, whisper "chg" = changequest 3051,3052."""
import os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, load_lengths
L = load_lengths(sys.argv[1])
def sql(q): return subprocess.run(["mysql", "-N", "-B", "ragnarok", "-e", q], stdout=subprocess.PIPE, text=True).stdout.strip()
sql("DELETE FROM quest WHERE char_id=150003 AND quest_id IN (3051,3052)")
s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); s.map_enter(pad13=b"BRK\x01")
st = Stream(s.map_sock, L); s.map_sock.sendall(struct.pack('<H', 0x7D)); st.drain(2)
m = b"chg\0"
s.map_sock.sendall(struct.pack("<HH", 0x96, 28 + len(m)) + rostub._fixed("npc:CondorTest", 24) + m)
add = msg = None
for pid, p in st.packets(2):
    if pid == 0x2b3 and struct.unpack_from("<I", p, 2)[0] == 3052: add = p[6]
    if pid in (0x8e, 0x17f) and b"condor" in p: msg = p[4:].split(b"\0")[0].decode("latin-1")
s.quit_game(wait=1)
print("0x2b3 for 3052 state:", add, "|", msg)
ok = add == 1 and msg is not None and msg.endswith("q3052 1")
print("ALL OK" if ok else "SOME FAILED")
