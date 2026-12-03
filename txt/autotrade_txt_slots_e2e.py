#!/usr/bin/env python3
"""autotrade_txt_slots_e2e.py <run dir>: on the TXT stand a restored autotrade shop finds its goods by what they
are, not by the old cart slot (prod 2026-12-03: goods dropped out of restored shops after a slot was sold out).
The vendor's cart: 20 Red Potions (slot 0), 10 Apples (slot 1), a Knife (slot 2); all three sold.
 1 the buyer buys all 10 apples: cart slot 1 is empty
 2 a restart (the TXT char-server loads the cart densely: the Knife moves to slot 1): the Knife is still sold,
   and so are the potions; save/autotrade.txt keeps the items' refine/cards (11 fields an item line)"""
import os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2elib import Stream, chat, enter_map, ensure_account, load_lengths  # noqa: E402
HERE = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
L = load_lengths()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % d) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run(["bash", os.path.join(HERE, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
def atfile():
    try: return open(os.path.join(run, "save", "autotrade.txt")).read()
    except FileNotFoundError: return ""
class C:
    def __init__(self, u, n):
        self.n = n; self.s = enter_map(u, "atpw1", n, log=lambda *a: None); self.st = Stream(self.s.map_sock, L); self.pk = []
    def pump(self, t):
        try:
            for x in self.st.packets(t): self.pk.append(x)
        except (ConnectionError, OSError): pass
    def cmd(self, t): chat(self.s.map_sock, self.n, t); self.pump(1.5)
    def send(self, b): self.s.map_sock.sendall(b)
    def quit(self):
        try: self.s.quit_game(wait=2)
        except Exception: pass
def vlist(c, vid):
    last = None
    for pid, p in c.pk:
        if pid == 0x133 and struct.unpack_from("<I", p, 4)[0] == vid: last = p
    out = {}
    if last:
        for off in range(8, len(last), 22):
            price, amount, idx, typ, nameid = struct.unpack_from("<IHHBH", last, off); out[nameid] = (price, amount, idx)
    return out
POT, APPLE, KNIFE = 501, 512, 1201

ensure_account("atst", "atpw1"); time.sleep(11); ensure_account("atsb", "atpw1")
srv("stop"); srv("start")
v = C("atst", "ATSt"); v.pump(2)
for t in ("@joblevel 10", "@job 5", "@allskill", "@option 0 0 8", "@item 501 20", "@item 512 10", "@item 1201 1", "@zeny 1000"):
    v.cmd(t)
inv = {}
for pid, p in v.pk:
    if pid == 0xa0:
        inv[struct.unpack_from("<H", p, 6)[0]] = struct.unpack_from("<H", p, 2)[0]
for nameid, amount in ((POT, 20), (APPLE, 10), (KNIFE, 1)):  # cart slots 0, 1, 2
    v.send(struct.pack("<HHI", 0x126, inv.get(nameid, 0), amount)); v.pump(1)
items = struct.pack("<HHI", 0 + 2, 20, 100) + struct.pack("<HHI", 1 + 2, 10, 50) + struct.pack("<HHI", 2 + 2, 1, 5000)
v.send(struct.pack("<HH80sB", 0x1b2, 85 + len(items), b"TXT slots", 1) + items); v.pump(2)
check("0 the shop opens", any(pid == 0x136 for pid, _ in v.pk), "inv=%s" % inv)
b = C("atsb", "ATSb"); b.pump(1); b.quit()
v.cmd("@autotrade"); time.sleep(2)
f = atfile()
aid = int(f.split("\t")[2]) if f.startswith("S\t") else 0
srv("stop")
path = os.path.join(run, "save", "athena.txt"); lines = open(path).read().split("\n")
for i, line in enumerate(lines):
    f2 = line.split("\t")
    if len(f2) > 5 and f2[2] == "ATSb":
        e = f2[4].split(","); e[2] = "100000"; f2[4] = ",".join(e); lines[i] = "\t".join(f2)
open(path, "w").write("\n".join(lines))
srv("start")
b = C("atsb", "ATSb"); b.pump(3)
b.send(struct.pack("<HI", 0x130, aid)); b.pump(2)
vl = vlist(b, aid)
if APPLE in vl:
    b.send(struct.pack("<HHIHH", 0x134, 12, aid, 10, vl[APPLE][2])); b.pump(3)
b.quit(); time.sleep(2)
check("1 the buyer bought all 10 apples", APPLE in vl and "\t512\t" not in atfile(), "list=%s file=%r" % (vl, atfile()))
srv("stop"); srv("start")
b = C("atsb", "ATSb"); b.pump(3)
b.send(struct.pack("<HI", 0x130, aid)); b.pump(2)
vl = vlist(b, aid); b.quit()
check("2a after the restart the Knife is still sold (its cart slot moved)", vl.get(KNIFE, (0, 0))[:2] == (5000, 1), "list=%s" % vl)
check("2b and the potions", vl.get(POT, (0, 0))[:2] == (100, 20), "list=%s" % vl)
lines = [l for l in atfile().split("\n") if l.startswith("I\t")]
check("2c the item lines keep refine/attribute/cards", lines and all(len(l.split("\t")) == 12 for l in lines), repr(atfile()))
srv("stop")
sys.exit(0 if ok else 1)
