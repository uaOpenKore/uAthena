#!/usr/bin/env python3
"""eden_e2e.py <run dir>: the engine bits the Eden Group HQ NPCs needed (S. 2026-12-01).
 1 Gym Pass: Ripped Cabus (payon 173,141) takes a Max Weight Up Scroll (7776): max weight +200
 2 the Gym Pass level survives a relog (ALL_INCCARRY 681 is in no job tree)
 3 sscanf: "%s Kitty Band" on "Black Kitty Band" sets "Black" and returns 1; "%d-%d" on "12-34" sets 12 and 34
 4 consumeitem 501 (Red Potion) heals without the potion
Test NPCs in testnpc/eden_test.txt (added to the run dir copy of conf/map_athena.conf for the run)."""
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
U, N = "edent1", "EdenTest1"
CONF = os.path.join(run, "conf/map_athena.conf")
LINE = "npc: %s/testnpc/eden_test.txt\n" % SP
orig = open(CONF).read()

class P:
    def __init__(self):
        self.s = enter_map(U, "edpw01", N, log=lambda *a: None); self.st = Stream(self.s.map_sock, L)
        self.s.map_sock.sendall(struct.pack("<H", 0x7d)); self.maxw = None; self.hp = None; self.names = {}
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
    sql("DELETE s FROM skill s JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE r FROM global_reg_value r JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
try:
    srv("stop"); clean()
    open(CONF, "w").write(orig + ("" if orig.endswith("\n") else "\n") + LINE)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', 'edpw01', 'M', 'a@a.com', 0)" % U)
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,str,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,50,10,100,2000,50,50,10,'payon',173,138,'prontera',150,150)" % (aid, N))
    cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % N))
    sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify) VALUES (%d,7776,1,0,1)" % cid)
    srv("start"); time.sleep(3)
    p = P(); w0 = p.maxw
    p.talk("Ripped Cabus", [1])
    w1 = p.maxw
    check("1 Gym Pass: max weight +200 for a Max Weight Up Scroll", w0 is not None and w1 == w0 + 2000, (w0, w1))
    p.quit(); time.sleep(2)
    p = P()
    check("2 the Gym Pass level survives a relog", p.maxw == w1, (w1, p.maxw))
    t = p.talk("EdenSscanf", [])
    check('3 sscanf: "Black", 1; 12 and 34', "word=Black n=1" in t and "a=12 b=34 n=2" in t, t)
    hp0 = p.hp
    p.talk("EdenConsume", [])
    check("4 consumeitem 501 heals without the potion", p.hp is not None and hp0 is not None and p.hp > hp0, (hp0, p.hp))
    p.quit()
finally:
    srv("stop"); open(CONF, "w").write(orig); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
