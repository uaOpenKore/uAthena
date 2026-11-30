#!/usr/bin/env python3
"""merc_e2e.py <run dir>: hiring a mercenary (rathena npc/other/mercenary_rent.txt backported, S. 2026-12-01).
 1 Mercenary Manager#Spear (prontera 41,337): Hire, grade 1 -> 7 000 zeny less, a Spearman Mercenary Summon
   Scroll Level 1 (12173) in the bag
 2 using the scroll summons the mercenary (0x29b mercenary info)
 3 Mercenary Merchant#Spear (prontera 30,337) opens its goods menu (insertchar in the prices)"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402,F401
from e2elib import Stream, load_lengths, enter_map  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths()
U, N = "merct1", "MercTest1"
CONF = os.path.join(run, "conf/map_athena.conf")
orig = open(CONF).read()

class P:
    def __init__(self):
        self.s = enter_map(U, "mcpw01", N, log=lambda *a: None); self.st = Stream(self.s.map_sock, L)
        self.s.map_sock.sendall(struct.pack("<H", 0x7d)); self.maxw = None; self.hp = None; self.names = {}; self.merc = False; self.zeny = None; self.items = {}
        self.pump(3)
    def pump(self, secs, out=None):
        ids = []
        for pid, p in self.st.packets(secs):
            if out is not None: out.append((pid, p))
            if pid == 0xb0:
                t, v = struct.unpack_from("<HI", p, 2)
                if t == 25: self.maxw = v
                if t == 5: self.hp = v
            if pid in (0x78, 0x7c): ids.append(struct.unpack_from("<I", p, 2)[0])
            if pid == 0x29b: self.merc = True
            if pid == 0xb1 and struct.unpack_from("<H", p, 2)[0] == 20: self.zeny = struct.unpack_from("<I", p, 4)[0]
            if pid in (0xa0, 0x29a, 0x2d4):
                self.items[struct.unpack_from("<H", p, 2)[0]] = struct.unpack_from("<H", p, 6)[0]
        for i in ids: self.s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
        if ids:
            for pid, p in self.st.packets(2):
                if pid == 0x95: self.names[p[6:30].split(b"\0")[0].decode("latin-1")] = struct.unpack_from("<I", p, 2)[0]
    def talk(self, name, choices):
        """click, answer every next / menu (choices in order), close; returns the dialog text"""
        nid = [v for k, v in self.names.items() if k.startswith(name)]
        nid = nid[0] if nid else 0
        self.s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
        text, ch = [], list(choices)
        for _ in range(40):
            got = []
            self.pump(1.5, got)
            if not got: break
            done = False
            for pid, p in got:
                if pid == 0xb4: text.append(p[8:].split(b"\0")[0].decode("latin-1"))
                if pid == 0xb5: self.s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
                if pid == 0xb7: self.s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, ch.pop(0) if ch else 255))
                if pid == 0xb6: self.s.map_sock.sendall(struct.pack("<HI", 0x146, nid)); done = True
            if done:
                self.pump(1.5); break
        return text
    def quit(self):
        try: self.s.quit_game(wait=2)
        except Exception: pass

def clean():
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE m FROM mercenary m JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE m FROM mercenary_owner m JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', 'mcpw01', 'M', 'a@a.com', 0)" % U)
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,zeny,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',1,40,20,800,800,50,50,100000,'prontera',36,334,'prontera',150,150)" % (aid, N))
    cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % N))
    srv("start"); time.sleep(3)
    p = P(); z0 = p.zeny
    t = p.talk("Mercenary Manager", [1, 1, 1])
    idx = [i for i, nid in p.items.items() if nid == 12173]
    check("1 hired a grade 1 spearman: the scroll 12173 in the bag", bool(idx), (p.items, t[-4:]))
    check("1 the fee was taken (7 000)", p.zeny is not None and z0 - p.zeny == 7000, (z0, p.zeny))
    if idx:
        p.s.map_sock.sendall(struct.pack("<HHHI", 0x9f, 0, idx[0], 0)[:4] + struct.pack("<H", idx[0]) + bytes(4) + struct.pack("<I", aid))
        p.pump(3)
    check("2 the scroll summons the mercenary", p.merc)
    t = p.talk("Mercenary Merchant", [255])
    check("3 the Mercenary Merchant talks (goods list)", any("Merchant" in x or "goods" in x for x in t), t[:3])
    p.quit()
finally:
    srv("stop"); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
