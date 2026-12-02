#!/usr/bin/env python3
"""rentmarket_txt_e2e.py <run dir>: the rental market on the TXT stand (map-server store save/rental_market.txt).
The stand's first account is GM 99 (the owner); a second account rents.
 1 the owner lists a Knife (price 1000, deposit 10000, 3 days): the file has the listing, the knife is gone
 2 the renter rents it for 2 days: pays 11000, gets the copy (0xa0 with the knife), the file says rented
 3 a restart keeps the rental (the file is read back), and the copy keeps its end: athena.txt writes the
   expire time as a 12th field of the item (it used to drop it, so every rental became permanent after a relog)
 4 the renter gives it back early: whole deposit back, the listing free in the file
 5 the owner collects the income (980) and takes the knife back: the file is empty"""
import os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2elib import Stream, chat, enter_map, ensure_account, load_lengths  # noqa: E402
HERE = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
L = load_lengths()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run(["bash", os.path.join(HERE, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
def rfile():
    try: return [l.split("\t") for l in open(os.path.join(run, "save", "rental_market.txt")).read().split("\n") if l.startswith(("L", "P"))]
    except FileNotFoundError: return []
SPAWN = (0x78, 0x7c, 0x22a, 0x22b, 0x7f9, 0x857, 0x858, 0x915, 0x9dd, 0x9fe, 0x9ff)

class C:
    def __init__(self, u, n):
        self.n = n; self.s = enter_map(u, "rmpw1", n, log=lambda *a: None); self.st = Stream(self.s.map_sock, L); self.pk = []
        self.s.map_sock.sendall(struct.pack("<H", 0x7d)); self.pump(2)
    def pump(self, t):
        try:
            for x in self.st.packets(t): self.pk.append(x)
        except (ConnectionError, OSError): pass
    def cmd(self, t):
        chat(self.s.map_sock, self.n, t); self.pump(1.5)
        if any(pid == 0x91 for pid, p in self.pk[-20:]):  # a warp: the client must say the map is loaded again
            self.s.map_sock.sendall(struct.pack("<H", 0x7d)); self.pump(1.5)
    def zeny(self):
        z = None
        for pid, p in self.pk:
            if pid == 0xb1 and struct.unpack_from("<H", p, 2)[0] == 20: z = struct.unpack_from("<I", p, 4)[0]
        return z
    def broker(self):
        ids = set()
        for pid, p in self.pk:
            if pid in SPAWN: ids.add(struct.unpack_from("<I", p, 2 if pid in (0x78, 0x7c, 0x22a, 0x22b) else 4)[0])
        for i in ids: self.s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
        self.pump(2)
        for pid, p in self.pk:
            if pid == 0x95 and p[6:30].split(b"\0")[0].startswith(b"Rental Broker"): return struct.unpack_from("<I", p, 2)[0]
        return 0
    def talk(self, choices):
        nid = self.broker(); lines, q = [], list(choices)
        if not nid: return ["(no broker)"]
        self.s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
        for _ in range(60):
            got = list(self.st.packets(1.5)); self.pk += got
            if not got: break
            done = False
            for pid, p in got:
                if pid == 0xb4: lines.append(p[8:].split(b"\0")[0].decode("latin-1"))
                elif pid == 0xb5: self.s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
                elif pid == 0xb7: self.s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, q.pop(0) if q else 255))
                elif pid == 0x142: self.s.map_sock.sendall(struct.pack("<HIi", 0x143, nid, q.pop(0) if q else 0))
                elif pid == 0xb6: self.s.map_sock.sendall(struct.pack("<HI", 0x146, nid)); done = True
            if done: break
        self.pump(1)
        return lines
    def quit(self):
        try: self.s.quit_game(wait=2)
        except Exception: pass

srv("start"); time.sleep(20)
ensure_account("rmowner", "rmpw1"); time.sleep(11); ensure_account("rmrenter", "rmpw1")
srv("stop")
try: os.remove(os.path.join(run, "save", "rental_market.txt"))
except FileNotFoundError: pass
srv("start")
for u, n in (("rmowner", "RMOwn"), ("rmrenter", "RMRen")):  # warm-up: the first-login dialogs must not block the commands
    w = C(u, n); w.pump(3); w.quit()
o = C("rmowner", "RMOwn")
for t in ("@warp prontera 148 90", "@item 1201", "@zeny 200000"):
    o.cmd(t)
print("gm replies:", [p[4:].split(b"\0")[0] for pid, p in o.pk if pid == 0x8e])
o.quit()
# the renter: brought to the broker and given zeny by the GM (both online at once)
r = C("rmrenter", "RMRen")
o = C("rmowner", "RMOwn")
o.cmd("@recall RMRen"); o.cmd("#zeny 50000 RMRen")
print("gm replies 2:", [p[4:].split(b"\0")[0] for pid, p in o.pk if pid == 0x8e][-3:])
o.quit(); r.quit()

o = C("rmowner", "RMOwn")
lines = o.talk([4, 1, 1000, 10000, 3, 1, 1]); o.quit()
f = rfile()
check("1 listed: the file has the knife, free", any(x[0] == "L" and x[4] == "1201" and x[14] == "0" for x in f), (f, lines[-2:]))

r = C("rmrenter", "RMRen")
z0 = r.zeny()
lines = r.talk([2, 1, 1, 2, 1])
got = [p for pid, p in r.pk if pid == 0xa0 and struct.unpack_from("<H", p, 6)[0] == 1201]
r.quit()
f = rfile()
check("2 rented: the copy came, the file says rented", got and any(x[0] == "L" and x[14] == "1" for x in f), (lines[-3:], f, z0))
srv("stop")
inv = [e for l in open(os.path.join(run, "save", "athena.txt"), encoding="latin-1") if "\tRMRen\t" in l for e in l.split("\t")[15].split()]
tag = next((x[17] for x in rfile() if x[0] == "L"), None)
check("3 the copy is saved with its end (12th field = the rental's tag)", any(e.split(",")[1] == "1201" and len(e.split(",")) == 12 and e.split(",")[11] == tag for e in inv), (inv, tag))
srv("start")
f = rfile()
check("3 after a restart the rental is still there", any(x[0] == "L" and x[14] == "1" for x in f), f)
r = C("rmrenter", "RMRen")
lines = r.talk([3, 1, 1, 1]); r.quit()
f = rfile()
check("4 early return: deposit back, the listing free", "The deposit you get back:" in lines and any(x[0] == "L" and x[14] == "0" for x in f), (lines[-4:], f))
o = C("rmowner", "RMOwn")
l1 = o.talk([6, 1])
l2 = o.talk([5, 1, 1])
o.quit()
f = rfile()
check("5 income 980 collected and the knife taken back: the file is empty", "^0055FF980 z^000000" in l1 and "Here is your item." in l2 and not f, (l1[-3:], l2[-2:], f))
srv("stop")
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
