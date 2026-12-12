#!/usr/bin/env python3
"""brkleak_e2e.py: a BornRok map login (build >= 172) makes the map-server load client_iteminfo.txt and send it
(0x7b00). On prod 12.12 the shutdown leak list had 218 x clif.c 8583/8584 (the item names / descriptions of that
table, never freed). This drives the load; run_leaks.sh then checks the map-server stops with no leak.
Usage: python3 -I brkleak_e2e.py <PacketTable.cpp>"""
import os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub  # noqa: E402
from elemark_e2e import USER, PW, Stream, load_lengths  # noqa: E402

class BrkSession(rostub.Session):
    def map_enter(self, timeout=15):
        # as BornRok 0.0.213: bytes 2-3 = its build, bytes 13-15 "BRK" + capability byte
        s = rostub.socket.create_connection((rostub.HOST, rostub.MAP_PORT), timeout=timeout)
        self.map_sock = s
        pkt = (struct.pack("<H", 0x9b) + struct.pack("<H", 213) + struct.pack("<I", self.aid) + b"\x65"
               + struct.pack("<I", self.cid) + b"BRK\x01" + struct.pack("<I", self.lid1)
               + struct.pack("<I", int(time.time() * 1000) & 0xFFFFFFFF) + bytes([self.sex or 0]))
        assert len(pkt) == 26
        s.sendall(pkt)
        dl = time.time() + timeout
        rostub._recv_exact(s, 4, dl)
        cmd = struct.unpack("<H", rostub._recv_exact(s, 2, dl))[0]
        assert cmd == 0x73, hex(cmd)
        rostub._recv_exact(s, 9, dl)
        s.sendall(struct.pack("<H", 0x7d))
        return ("ok", None)

s = BrkSession(USER, PW, log=lambda *a: None)
s.login(); _, res = s.char_enter(); s.select_char(res[1][0][0]); s.map_enter()
st = Stream(s.map_sock, load_lengths(sys.argv[1]))
ids = set()
try:
    for pid, _ in st.packets(4):
        ids.add(pid)
except Exception as e:
    print("stream:", e)
print("0x7b00 received" if 0x7b00 in ids else "0x7b00 NOT received", flush=True)
s.quit_game(wait=1)
