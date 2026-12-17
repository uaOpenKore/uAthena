#!/usr/bin/env python3
"""atfinal_e2e.py <run dir>: a shutdown with autotrade shops (17.12 prod: map-server abort at the 03:01 stop,
"aFree is freed pointer map.c@map_quit_ack" + "250 of 257 final save(s) acknowledged -- THE REST MAY BE LOST").
A shop stands under AUTOTRADE_ID(cid); its save ack and map_quit_ack looked it up / removed it by the account id.
Account atmul: M1 and M2 autotrade, P plays on (online at the stop). SIGINT the map-server, then:
 1 the map-server exits by itself (no abort), "Successfully terminated."
 2 no "freed pointer" error from the memory manager
 3 every final save is acknowledged (no "MAY BE LOST")
 4 no memory leaks"""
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


def stop_map_wait(sec):
    pid = int(open(os.path.join(run, "map.pid")).read())
    os.kill(pid, 2)
    end = time.time() + sec
    while time.time() < end:
        try: os.kill(pid, 0)
        except OSError: return True
        try:
            if open("/proc/%d/stat" % pid).read().split()[2] == "Z": return True
        except OSError: return True
        time.sleep(0.5)
    return False

try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 0)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    mkchar(aid, 0, "AtmM1", 5, 148, 1000); mkchar(aid, 1, "AtmM2", 5, 152, 1000); mkchar(aid, 2, "AtmP", 1, 160, 0)
    srv("start"); time.sleep(8)
    m1 = Client(U, 0); open_shop(m1, "AtmM1", b"Shop One")
    m2 = Client(U, 1); m2.pump(2); open_shop(m2, "AtmM2", b"Shop Two")
    p = Client(U, 2); p.pump(3)
    out = os.path.join(run, "map.out")
    mark = len(open(out, errors="replace").read())
    exited = stop_map_wait(150)
    log = open(out, errors="replace").read()[mark:]
    acks = [l for l in log.splitlines() if "final save(s) acknowledged" in l]
    check("1 the map-server exits by itself, 'Successfully terminated.'", exited and "Successfully terminated." in log,
          (exited, log[-600:]))
    check("2 no 'freed pointer' from the memory manager", "freed pointer" not in log,
          [l for l in log.splitlines() if "freed pointer" in l][:3])
    check("3 every final save acknowledged", bool(acks) and all("MAY BE LOST" not in l for l in acks), acks)
    check("4 no memory leaks", "No memory leaks found" in log, log[-400:])
finally:
    srv("stop"); clean()
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
