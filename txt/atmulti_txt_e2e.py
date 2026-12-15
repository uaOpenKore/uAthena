#!/usr/bin/env python3
"""atmulti_txt_e2e.py <run dir>: several autotrade shops of one account while the account plays another
character (S. 15.12), TXT stand. A shop stands under its own unit id AUTOTRADE_ID(cid) = 2000000000 + cid.
The stand's first account (GM 99) gets three characters: M1 and M2 open shops and go @autotrade, P plays.
 1 M1 autotrades, the account logs in M2 and opens a second shop: both in save/autotrade.txt
 2 the account plays P: an observer sees both boards (their ids are the shops' own) and buys from both
 3 P is still in the game
 4 the account selects M1: M1's shop goes (M1 gets in), M2's stays"""
import os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub  # noqa: E402
from e2elib import Stream, chat, ensure_account, load_lengths  # noqa: E402
HERE = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
L = load_lengths()
ok = True
AT = 2000000000
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run(["bash", os.path.join(HERE, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
def atfile():
    try: return open(os.path.join(run, "save", "autotrade.txt")).read()
    except FileNotFoundError: return ""
class C:
    def __init__(self, u, slot, name):
        self.n = name
        end = time.time() + 40
        while True:
            try:
                s = rostub.Session(u, "atpw1", log=lambda *a: None); s.login()
                _, res = s.char_enter()
                if res[0] == "list" and not any(c[0] == slot for c in res[1]):
                    s.make_char(name, slot=slot)
                s.select_char(slot)
                if s.map_enter()[0] == "ok": break
            except Exception:
                pass
            if time.time() > end: raise RuntimeError("cannot log in %s/%d" % (u, slot))
            time.sleep(2)
        self.s = s; self.st = Stream(s.map_sock, L); self.pk = []
    def pump(self, t):
        """Also walks through an NPC dialog (a new character's first-login language offer): next, cancel, close."""
        try:
            for pid, p in self.st.packets(t):
                self.pk.append((pid, p))
                if pid == 0xb5: self.send(struct.pack("<HI", 0xb9, struct.unpack_from("<I", p, 2)[0]))
                elif pid == 0xb7: self.send(struct.pack("<HIB", 0xb8, struct.unpack_from("<I", p, 4)[0], 255))
                elif pid == 0xb6: self.send(struct.pack("<HI", 0x146, struct.unpack_from("<I", p, 2)[0]))
        except (ConnectionError, OSError): pass
    def cmd(self, t): chat(self.s.map_sock, self.n, t); self.pump(1.5)
    def send(self, b): self.s.map_sock.sendall(b)
    def quit(self):
        try: self.s.quit_game(wait=2)
        except Exception: pass
def shop(u, slot, name, title):
    v = C(u, slot, name); v.pump(2)
    for t in ("@jlevel 10", "@job 5", "@allskill", "@option 0 0 8"):
        v.cmd(t)
    v.quit(); time.sleep(3)  # a new Merchant's cart takes items only after a relog
    v = C(u, slot, name); v.pump(2)
    for t in ("@item 501 20", "@zeny 1000"):
        v.cmd(t)
    idx = None
    for pid, p in v.pk:
        if pid == 0xa0 and struct.unpack_from("<H", p, 6)[0] == 501: idx = struct.unpack_from("<H", p, 2)[0]
    v.send(struct.pack("<HHI", 0x126, idx or 0, 20)); v.pump(2)
    items = struct.pack("<HHI", 2, 20, 100)
    v.send(struct.pack("<HH80sB", 0x1b2, 85 + len(items), title, 1) + items); v.pump(2)
    opened = any(pid == 0x136 for pid, _ in v.pk)
    v.cmd("@autotrade"); v.quit(); time.sleep(3)
    return opened
def boards(c):
    return {p[6:86].split(b"\0")[0].decode("latin-1"): struct.unpack_from("<I", p, 2)[0] for pid, p in c.pk if pid == 0x131}
def buy(o, vid, n):
    o.pk.clear(); o.send(struct.pack("<HI", 0x130, vid)); o.pump(2)
    for pid, p in o.pk:
        if pid == 0x133 and struct.unpack_from("<I", p, 4)[0] == vid and len(p) >= 30:
            o.send(struct.pack("<HHIHH", 0x134, 12, vid, n, struct.unpack_from("<H", p, 14)[0])); o.pump(2)
            return True
    return False

ensure_account("atmt", "atpw1"); time.sleep(11); ensure_account("atmo", "atpw1")
srv("stop"); srv("start")  # the GM list (the first account is GM 99) reaches the map-server at a start
o1 = shop("atmt", 0, "AtmTM1", b"TXT One")
o2 = shop("atmt", 1, "AtmTM2", b"TXT Two")
f = atfile()
check("1 M1 and M2 of one account both autotrade", o1 and o2 and "TXT One" in f and "TXT Two" in f, (o1, o2, f))
p = C("atmt", 2, "AtmTP"); p.pump(4); p.quit(); time.sleep(3)  # a new character's first login (welcome, language offer)
p = C("atmt", 2, "AtmTP"); p.pump(3)
# the observer (a new character, no zeny) only looks; P (GM: @zeny) buys from the account's own shops
o = C("atmo", 0, "AtmTO"); o.pump(4)
b = boards(o)
check("2a the account plays P: an observer sees both shops", "TXT One" in b and "TXT Two" in b, b)
check("2b the shops stand under their own ids", all(v >= AT for v in b.values()), b)
p.cmd("@zeny 100000")
b1 = "TXT One" in b and buy(p, b["TXT One"], 3)
b2 = "TXT Two" in b and buy(p, b["TXT Two"], 2)
time.sleep(1); f = atfile()
check("2c P (the same account) buys from both shops", b1 and b2 and "\t501\t17\t100" in f and "\t501\t18\t100" in f, (b1, b2, f))
check("3 P is still in the game", not any(pid == 0x81 for pid, _ in p.pk))
p.quit(); o.quit(); time.sleep(3)
check("3b P got all of its registry (authenticated, not taken by a shop)",
      "(not authenticated)" not in open(os.path.join(run, "map.out"), errors="replace").read().split("'AtmTP' logged in")[-1])
m1 = C("atmt", 0, "AtmTM1"); m1.pump(3); time.sleep(1)
f = atfile()
check("4 the account selects M1: its shop goes, M2's stays", "TXT One" not in f and "TXT Two" in f, f)
m1.quit()
srv("stop")
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
