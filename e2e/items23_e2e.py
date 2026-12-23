#!/usr/bin/env python3
"""Uses / equips / socket-equips every item of a list on a live stand and reports what the server answered.
Usage: items23_e2e.py <PacketTable.cpp> <ids.json> <server root>   (stand conf: gm_all_equipment: 99)
Prints per item: OK/FAIL + changed stats (0xb0), started states (0x196), packets with items, warps (0x91), menus."""
import os, struct, sys, json, re, collections
sys.path.insert(0, os.environ.get("E2E_TOOLS", os.path.dirname(os.path.abspath(__file__))))
import rostub
from elemark_e2e import Stream, chat, load_lengths
L = load_lengths(sys.argv[1]); ids = json.load(open(sys.argv[2])); R = sys.argv[3]
db = {}
for f in ("item_db.txt", "item_db2.txt"):
    for l in open(R + "/db/" + f, encoding="latin1"):
        m = re.match(r"(\d+),", l)
        if m: db[int(m[1])] = l.split(",")
s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login()
_, (k, c) = s.char_enter(); s.select_char(c[0][0]); assert s.map_enter()[0] == "ok"
sock = s.map_sock; st = Stream(sock, L); st.drain(3)
aid = s.aid
def cmd(x, t=0.6):
    chat(sock, x); return run(t)
def run(t, menu=None):
    ev = collections.OrderedDict()
    for pid, p in st.packets(t):
        if pid == 0x91: sock.sendall(struct.pack("<H", 0x7D)); ev["warp"] = p[2:18].split(b"\0")[0].decode()
        elif pid in (0xA0, 0x2D4): ev.setdefault("item", []).append((struct.unpack_from("<H", p, 6)[0], struct.unpack_from("<H", p, 4)[0], struct.unpack_from("<H", p, 2)[0]))
        elif pid in (0xB0, 0xB1): ev.setdefault("st", {})[struct.unpack_from("<H", p, 2)[0]] = struct.unpack_from("<i", p, 4)[0]
        elif pid == 0x141: ev.setdefault("st", {})["p%d" % struct.unpack_from("<I", p, 2)[0]] = struct.unpack_from("<i", p, 10)[0]
        elif pid in (0x196, 0x43F): ev.setdefault("sc", []).append((struct.unpack_from("<H", p, 2)[0], p[8]))
        elif pid == 0x1C8: ev["use"] = p[12]
        elif pid == 0xA8: ev["use"] = p[6]
        elif pid == 0xAA: ev["eq"] = p[6]
        elif pid == 0xAC: ev["uneq"] = p[6]
        elif pid == 0xB7:
            npc = struct.unpack_from("<I", p, 4)[0]; ev["menu"] = p[8:].split(b"\0")[0].decode("latin1").count(":") + 1
            sock.sendall(struct.pack("<HIB", 0xB8, npc, 255 if menu is None else menu))
        elif pid == 0xB6: sock.sendall(struct.pack("<HI", 0x146, struct.unpack_from("<I", p, 2)[0]))
        elif pid == 0x147: ev["itemskill"] = struct.unpack_from("<H", p, 2)[0]
        elif pid == 0x29B: ev["merc"] = 1
        elif pid == 0x111: ev.setdefault("skill", []).append((struct.unpack_from("<H", p, 2)[0], struct.unpack_from("<H", p, 8)[0]))
    return ev
def got(ev, nid):
    for n, a, i in ev.get("item", []):
        if n == nid: return i
fails = []
for x in ("@alive", "@job 4008", "@lvup 98", "@allskill", "@itemreset", "@str -300", "@str 99", "@agi -300", "@agi 99", "@luk -300", "@luk 99", "@dex -300", "@dex 99", "@speed 150"): cmd(x)
for nid in ids:
    if nid not in db: print(nid, "not in db"); fails.append(nid); continue
    t = int(db[nid][3]); name = db[nid][1]
    if t in (4, 5, 6, 8, 10):
        w = nid
        ev = cmd("@item2 2301 1 1 0 0 %d 0 0 0" % nid if t == 6 else "@item %d 1" % nid, 0.5)
        if t == 6: w = 2301
        i = got(ev, w)
        if i is None: print("FAIL", nid, name, "not given", dict(ev)); fails.append(nid); continue
        if t == 8: print("ok  ", nid, name, "given (pet armor)"); cmd("@itemreset", 0.3); continue
        loc = 16 if t == 6 else int(db[nid][14] or 0)
        sock.sendall(struct.pack("<HHH", 0xA9, i, loc)); ev = run(0.5)
        ok = ev.get("eq") == 1
        print("ok  " if ok else "FAIL", nid, name, "equip", {k: v for k, v in ev.items() if k != "eq"}, flush=True)
        if not ok: fails.append(nid)
        sock.sendall(struct.pack("<HH", 0xAB, i)); run(0.3); cmd("@itemreset", 0.3)
    elif t in (0, 2, 11, 18):
        cmd("@heal", 0.2); i = got(cmd("@item %d 1" % nid, 0.5), nid)
        if i is None: print("FAIL", nid, name, "not given"); fails.append(nid); continue
        cl = "F_Cash" in ",".join(db[nid])
        sock.sendall(struct.pack("<H", 0x9F) + b"\0\0" + struct.pack("<H", i) + b"\0" * 4 + struct.pack("<I", aid)); ev = run(2.0 if cl else 0.8, 1)
        ok = ev.get("use") == 1
        print("ok  " if ok else "FAIL", nid, name, "use", {k: v for k, v in ev.items() if k != "use"}, flush=True)
        if not ok: fails.append(nid)
        if "warp" in ev: cmd("@warp prontera 150 190", 2)
        cmd("@itemreset", 0.3)
    else: print("ok  ", nid, name, "type", t, "nothing to use")
print("FAILED:", fails if fails else "none")
cmd("@itemreset"); s.quit_game()
