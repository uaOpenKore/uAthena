#!/usr/bin/env python3
"""atmulti_e2e.py <run dir>: several autotrade shops of one account, while the account plays another character
(S. 2026-12-15: "игрок должен иметь возможность играть другим чаром пока мерчант стоит на автотрейде, и может
быть несколько мерчантов на автотрейде у одного аккаунта").
Account atmul: M1 (slot 0) and M2 (slot 1) are merchants with carts, P (slot 2) plays. Observer O (another account)
stands next to the shops.
 1 M1 opens a shop and goes @autotrade: O sees it
 2 the account logs in M2: M1's shop still stands; M2 opens a shop + @autotrade: both stand
 3 the account logs in P and plays (stays on the map): both shops still stand, O buys from M1 and M2
 4 M1's and M2's zeny in the DB include the sales (the shops save while P plays)
 5 P logs out, the account logs in M1: M1's shop goes (the owner took it), M2's shop stays
 6 M1 has the sale's zeny and the unsold potions in its cart (nothing lost, nothing doubled)
 7 a restart while M2 autotrades and P plays again: M2's shop comes back, P logs in next to it
 8 P has the account storage open while M2's shop sells out and leaves: P's storage still works (the shop's
   last save must not drop the account's storage cache from under P), 2 of 5 Orange Potions to P"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub  # noqa: E402
sys.path.insert(0, SCR + "/e2e/tools")
from elemark_e2e import Stream, load_lengths  # noqa: E402
SP = SCR + "/e2e/tools"
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-uragnarok", "-pragnarok", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run(["bash", os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
LOOKS = []
L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
U, PW, UO = "atmul", "atmpw1", "atobs"
NAMES = ["AtmM1", "AtmM2", "AtmP"]
POT = 501
def cid(n): return sql("SELECT char_id FROM `char` WHERE name='%s'" % n)
def zeny(n): return int(sql("SELECT zeny FROM `char` WHERE name='%s'" % n) or -1)
def cart(n, nid): return int(sql("SELECT IFNULL(SUM(amount),0) FROM cart_inventory i JOIN `char` c USING(char_id) WHERE c.name='%s' AND nameid=%d" % (n, nid)) or 0)
def clean():
    sql("DELETE s FROM storage s JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    for u in (U, UO):
        for t in ("cart_inventory", "inventory", "skill", "autotrade_item", "autotrade_shop"):
            sql("DELETE t FROM `%s` t JOIN `char` c USING(char_id) JOIN login l ON c.account_id=l.account_id WHERE l.userid='%s'" % (t, u))
        sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u); sql("DELETE FROM login WHERE userid='%s'" % u)
def mkchar(aid, slot, name, cls, x, zen):
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,`option`,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,%d,'%s',%d,50,40,%d,2000,2000,200,200,%d,'prontera',%d,150,'prontera',150,150)" % (aid, slot, name, cls, zen, 8 if cls == 5 else 0, x))
    c = cid(name)
    if cls == 5:
        sql("INSERT INTO skill (char_id,id,lv) VALUES (%s,1,9),(%s,36,10),(%s,37,10),(%s,39,10),(%s,41,10)" % (c, c, c, c, c))
        sql("INSERT INTO cart_inventory (char_id,nameid,amount,identify) VALUES (%s,%d,20,1)" % (c, POT))

class Client:
    def __init__(self, user, slot):
        self.s = rostub.Session(user, PW, log=lambda *a: None)
        end = time.time() + 30
        while True:
            try:
                self.s.login(); self.s.char_enter(); self.s.select_char(slot)
                if self.s.map_enter()[0] == "ok": break
            except Exception:
                pass
            if time.time() > end: raise RuntimeError("cannot log in %s/%d" % (user, slot))
            time.sleep(1); self.s = rostub.Session(user, PW, log=lambda *a: None)
        self.st = Stream(self.s.map_sock, L); self.pk = []
    def pump(self, sec):
        try:
            for pid, p in self.st.packets(sec): self.pk.append((pid, p))
        except (ConnectionError, OSError):
            pass
    def send(self, b): self.s.map_sock.sendall(b)
    def chat(self, name, text):
        msg = ("%s : %s" % (name, text)).encode() + b"\0"; self.send(struct.pack("<HH", 0xf3, 4 + len(msg)) + msg)
    def quit(self):
        try: self.s.quit_game(wait=2)
        except Exception: pass

def open_shop(c, name, title):
    items = struct.pack("<HHI", 2, 20, 100)  # cart slot 0 (index 2): 20 potions at 100 z
    c.send(struct.pack("<HH80sB", 0x1b2, 85 + len(items), title, 1) + items); c.pump(2)
    c.chat(name, "@autotrade"); c.pump(2); c.quit(); time.sleep(3)

def look(o):
    """Re-enter the view: O walks away and back so every unit and board is sent again; {title: vid}."""
    o.pk.clear()
    o.chat("AtmObs", "@jump 100 100"); o.pump(1); o.send(struct.pack("<H", 0x7d)); o.pump(1)
    o.pk.clear(); o.chat("AtmObs", "@jump 150 151"); o.pump(1); o.send(struct.pack("<H", 0x7d)); o.pump(3)
    out = {}
    LOOKS.append(sorted(set(hex(pid) for pid, _ in o.pk)))
    for pid, p in o.pk:
        if pid == 0x131: out[p[6:86].split(b"\0")[0].decode("latin-1")] = struct.unpack_from("<I", p, 2)[0]
    return out

def buy(o, vid, n):
    o.pk.clear(); o.send(struct.pack("<HI", 0x130, vid)); o.pump(2)
    idx = None
    for pid, p in o.pk:
        if pid == 0x133 and struct.unpack_from("<I", p, 4)[0] == vid and len(p) >= 30:
            idx = struct.unpack_from("<H", p, 8 + 6)[0]
    if idx is None: return False
    o.send(struct.pack("<HHIHH", 0x134, 12, vid, n, idx)); o.pump(2)
    return True

try:
    srv("stop"); clean()
    for u in (U, UO):
        sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', %d)" % (u, PW, 99 if u == UO else 0))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U)); oid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % UO))
    mkchar(aid, 0, "AtmM1", 5, 148, 1000); mkchar(aid, 1, "AtmM2", 5, 152, 1000); mkchar(aid, 2, "AtmP", 1, 160, 0)
    mkchar(oid, 0, "AtmObs", 1, 150, 1000000)
    srv("start"); time.sleep(8)
    z1, z2 = zeny("AtmM1"), zeny("AtmM2")
    o = Client(UO, 0); o.pump(2)
    m1 = Client(U, 0); open_shop(m1, "AtmM1", b"Shop One")
    s = look(o)
    check("1 M1 autotrades: O sees its shop", "Shop One" in s, (s, LOOKS[-1]))
    m2 = Client(U, 1); m2.pump(2)
    s = look(o)
    check("2a the account logs in M2: M1's shop still stands", "Shop One" in s, s)
    open_shop(m2, "AtmM2", b"Shop Two")
    s = look(o)
    check("2b M2 autotrades too: both shops stand", "Shop One" in s and "Shop Two" in s, s)
    p = Client(U, 2); p.pump(3)
    s = look(o)
    check("3a the account plays P: both shops still stand", "Shop One" in s and "Shop Two" in s, s)
    b1 = "Shop One" in s and buy(o, s["Shop One"], 3)
    b2 = "Shop Two" in s and buy(o, s["Shop Two"], 2)
    check("3b O buys from M1 and M2", b1 and b2, (b1, b2))
    time.sleep(2)
    check("3c P is still in the game", p.s.map_sock.fileno() >= 0 and not any(pid == 0x81 for pid, _ in p.pk))
    p.quit(); time.sleep(3)
    na = "CID:%s (not authenticated)" % cid("AtmP")
    check("3d P got all of its registry (authenticated, not taken by a shop)", na not in open(os.path.join(run, "map.out"), errors="replace").read())
    m1b = Client(U, 0); m1b.pump(3)
    s = look(o)
    check("5 the account logs in M1: M1's shop goes, M2's stays", "Shop One" not in s and "Shop Two" in s, s)
    m1b.quit(); o.quit(); time.sleep(3)
    sql("UPDATE login SET level=99 WHERE userid='%s'" % U)  # P opens the storage with @storage (step 8)
    sql("INSERT INTO storage (account_id,nameid,amount,identify) VALUES (%d,502,5,1)" % aid)
    srv("stop"); srv("start"); time.sleep(10)
    o = Client(UO, 0); o.pump(2)
    p = Client(U, 2); p.pump(3)
    s = look(o)
    check("7 after a restart: M2's shop is back, P plays meanwhile", "Shop Two" in s and "Shop One" not in s, s)
    p.chat("AtmP", "@storage"); p.pump(2)
    sold = "Shop Two" in s and buy(o, s["Shop Two"], 18); time.sleep(3)
    s = look(o)
    p.send(struct.pack("<H12xH2xI", 0xf7, 1, 2)); p.pump(2)  # packet_ver 22 movefromkafra (22 B): index@14 (+1), amount@18
    p.send(struct.pack("<H", 0x193)); p.pump(2); p.quit(); time.sleep(4)
    st = sql("SELECT IFNULL(SUM(amount),0) FROM storage WHERE account_id=%d AND nameid=502" % aid)
    inv = sql("SELECT IFNULL(SUM(amount),0) FROM inventory WHERE char_id=%s AND nameid=502" % cid("AtmP"))
    check("8 M2 sold out and left while P has the storage open: P still takes 2 of 5 Orange Potions",
          sold and "Shop Two" not in s and (st, inv) == ("3", "2"), (sold, s, st, inv))
    o.quit(); time.sleep(3)
    srv("stop")
    check("4/6 M1: zeny +300 (less tax), 17 potions in the cart", zeny("AtmM1") >= z1 + 300 * 0.9 and cart("AtmM1", POT) == 17,
          (zeny("AtmM1"), cart("AtmM1", POT)))
    check("4/8 M2: zeny +2000 (less tax), sold out", zeny("AtmM2") >= z2 + 2000 * 0.9 and cart("AtmM2", POT) == 0,
          (zeny("AtmM2"), cart("AtmM2", POT)))
finally:
    srv("stop"); clean()
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
