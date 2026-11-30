#!/usr/bin/env python3
"""cloak_e2e.py <run dir>: rAthena's cloaked NPCs (S. 2026-11-30) -- an NPC hidden from everyone but the players
a script shows it to. Two players stand next to the NPCs of testnpc/cloak_test.txt (added to the run dir copy of
conf/map_athena.conf for the run).
 1 entering the map, neither is sent script(CLOAKED) CloakA / CloakB or the duplicate of dummy_cloaked_npc; both
   see the plain NPCs; the script(DISABLED) one comes with OPTION_INVISIBLE, as after disablenpc
 2 A clicks CloakSelf: isnpccloaked says 1 before, 0 after cloakoffnpcself; A is sent CloakA, B is not
 3 A clicks CloakAll (cloakoffnpc for everyone): A and B are both sent CloakB
 4 A relogs: CloakA is hidden again (the per-player list goes with the session); CloakB stays shown
 5 A can talk to CloakA while it is shown to A; B clicking it by its id gets no dialog"""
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
ACC = [("clk01", "ClkA01", 175, 365), ("clk02", "ClkB02", 176, 364)]
CONF = os.path.join(run, "conf/map_athena.conf")
LINE = "npc: %s/testnpc/cloak_test.txt\n" % SP
orig = open(CONF).read()
SPAWN = (0x78, 0x7c, 0x22a, 0x22b, 0x7f9, 0x857, 0x858, 0x915, 0x9dd, 0x9fe, 0x9ff)

class Player:
    def __init__(self, user, name):
        self.user, self.name = user, name
        self.s = enter_map(user, "clkpw1", name, log=lambda *a: None)
        self.st = Stream(self.s.map_sock, L)
        self.s.map_sock.sendall(struct.pack("<H", 0x7d))  # map loaded -> the area comes in
        self.names = {}   # NPC name -> id, for every unit sent to this player
        self.opts = {}    # id -> option bits of its spawn packet
        self.pump(3)

    def pump(self, secs):
        """read for secs; every spawned unit is asked for its name"""
        ids, out = set(), []
        for pid, p in self.st.packets(secs):
            out.append((pid, p))
            if pid in SPAWN:
                i = struct.unpack_from("<I", p, 2 if pid in (0x78, 0x7c, 0x22a, 0x22b) else 4)[0]
                ids.add(i)
                if pid in (0x78, 0x7c): self.opts[i] = struct.unpack_from("<H", p, 12)[0]
        for i in ids:
            self.s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
        for pid, p in self.st.packets(2):
            out.append((pid, p))
            if pid == 0x95:
                self.names[p[6:30].split(b"\0")[0].decode("latin-1")] = struct.unpack_from("<I", p, 2)[0]
        return out

    def talk(self, nm):
        """click an NPC, read the dialog, close it; returns the dialog lines"""
        nid = self.names.get(nm + "#ct", 0)
        self.s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
        pk = self.pump(2)  # a unit shown by the script arrives while the dialog is open
        self.s.map_sock.sendall(struct.pack("<HI", 0x146, nid))
        pk += self.pump(2)
        return [p[8:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0xb4]

    def quit(self):
        try: self.s.quit_game(wait=2)
        except Exception: pass

def visible(p, nm): return nm + "#ct" in p.names

try:
    srv("stop")
    open(CONF, "w").write(orig + ("" if orig.endswith("\n") else "\n") + LINE)
    for u, n, x, y in ACC:
        sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u); sql("DELETE FROM login WHERE userid='%s'" % u)
        sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', 'clkpw1', 'M', 'a@a.com', 0)" % u)
        aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % u))
        sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
            "VALUES (%d,0,'%s',0,10,10,500,500,50,50,'prt_fild08',%d,%d,'prontera',150,150)" % (aid, n, x, y))
    srv("start"); time.sleep(10)
    a = Player(ACC[0][0], ACC[0][1]); b = Player(ACC[1][0], ACC[1][1])
    hidden = ["CloakA", "CloakB", "CloakDup"]
    check("1 entering: nobody is sent the cloaked NPCs",
          not any(visible(p, h) for p in (a, b) for h in hidden), (sorted(a.names), sorted(b.names)))
    check("1 entering: both see the plain NPCs", all(visible(p, n) for p in (a, b) for n in ("CloakSelf", "CloakAll")),
          (sorted(a.names), sorted(b.names)))
    check("1 script(DISABLED): sent with OPTION_INVISIBLE",
          all(visible(p, "CloakOff") and p.opts.get(p.names["CloakOff#ct"], 0) & 0x40 for p in (a, b)),
          [p.opts.get(p.names.get("CloakOff#ct")) for p in (a, b)])
    lines = a.talk("CloakSelf")
    check("2 isnpccloaked: 1 before, 0 after cloakoffnpcself", "before 1" in lines and "after 0" in lines, lines)
    b.pump(2)
    check("2 A is sent CloakA", visible(a, "CloakA"), sorted(a.names))
    check("2 B is not", not visible(b, "CloakA"), sorted(b.names))
    lines = a.talk("CloakA")
    check("5 A can talk to CloakA", "I am CloakA" in lines, lines)
    b.names["CloakA#ct"] = a.names["CloakA#ct"]; lines = b.talk("CloakA"); del b.names["CloakA#ct"]
    check("5 B clicking CloakA by its id gets no dialog", not lines, lines)
    a.talk("CloakAll"); b.pump(2)
    check("3 cloakoffnpc for everyone: A and B are sent CloakB", visible(a, "CloakB") and visible(b, "CloakB"),
          (sorted(a.names), sorted(b.names)))
    check("3 B still does not see CloakA", not visible(b, "CloakA"), sorted(b.names))
    a.quit(); time.sleep(2)
    a = Player(ACC[0][0], ACC[0][1])
    check("4 after relog CloakA is hidden from A again", not visible(a, "CloakA"), sorted(a.names))
    check("4 CloakB stays shown", visible(a, "CloakB"), sorted(a.names))
    a.quit(); b.quit()
finally:
    srv("stop")
    open(CONF, "w").write(orig)
    for u, n, x, y in ACC:
        sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u); sql("DELETE FROM login WHERE userid='%s'" % u)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
