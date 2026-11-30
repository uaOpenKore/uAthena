#!/usr/bin/env python3
"""mvpannounce_e2e.py <run dir>: script-summoned MVPs announce their death in the MVP-timer format (S. 2026-11-30).
Quest bosses and invasions are summoned by scripts, not spawned, so the map-server's respawn announce never covered
them; their death events now call F_MvpAnnounce. A death event runs with the killer attached (mob_dead); test-only
NPCs (testnpc/thana_trigger.txt, added to the run dir copy of conf/map_athena.conf for the run) run each event
for the player who clicks them.
 1 Thanatos Tower: "[MVP] Thanatos Phantom was defeated by <player> on thana_boss. Back in 2:00:00."
 2 Ktullanux (ice_dun03): "... Ktullanux ... on ice_dun03. Back in 2:00:00."
 3 Biolab 3: the summoned one of the six by name, on lhz_dun03, back in 2:00:00
 4 the Niflheim invasion: "Lord Of Death ... on niflheim. Back in 2:13:00." """
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths, enter_map, chat  # noqa: E402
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
U, N = "thgm01", "ThGm01"
CONF = os.path.join(run, "conf/map_athena.conf")
LINE = "npc: %s/testnpc/thana_trigger.txt\n" % SP
orig = open(CONF).read()
try:
    srv("stop")
    open(CONF, "w").write(orig + ("" if orig.endswith("\n") else "\n") + LINE)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', 'thpw01', 'M', 'a@a.com', 99)" % U)
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,99,50,9000,9000,500,500,'thana_boss',139,129,'prontera',150,150)" % (aid, N))
    srv("start"); time.sleep(10)
    SPOT = {"MvpThana": "thana_boss 139 129", "MvpKtull": "ice_dun03 148 163", "MvpBio": "lhz_dun03 132 148",
            "MvpNif": "niflheim 199 149"}
    def click(nm):
        """a fresh session per click, warped next to the stand-in on the event NPC's map"""
        s = enter_map(U, "thpw01", N, log=lambda *a: None); st = Stream(s.map_sock, L)
        list(st.packets(2))
        chat(s.map_sock, N, "@warp " + SPOT[nm])
        w = list(st.packets(1)); s.map_sock.sendall(struct.pack("<H", 0x7d))
        pk = list(st.packets(3))
        ids = set(struct.unpack_from("<I", p, 2)[0] for pid, p in pk if pid in (0x78, 0x7c))
        for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
        npc = {n.decode(): i for i, n in
               [(struct.unpack_from("<I", p, 2)[0], p[6:30].split(b"\0")[0]) for pid, p in st.packets(2) if pid == 0x95]}
        s.map_sock.sendall(struct.pack("<HIB", 0x90, npc.get(nm, 0), 1))
        pk = list(st.packets(2))
        s.map_sock.sendall(struct.pack("<HI", 0x146, npc.get(nm, 0)))  # close the dialog -> the queued event runs
        pk += list(st.packets(3))
        try: s.quit_game(wait=2)
        except Exception: pass
        time.sleep(1)
        return [p[4:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0x9a]
    bc = click("MvpThana")
    check('1 Thanatos Tower: "[MVP] Thanatos Phantom was defeated by %s on thana_boss. Back in 2:00:00."' % N,
          "[MVP] Thanatos Phantom was defeated by %s on thana_boss. Back in 2:00:00." % N in bc, bc)
    bc = click("MvpKtull")
    check("2 Ktullanux on ice_dun03, back in 2:00:00", "[MVP] Ktullanux was defeated by %s on ice_dun03. Back in 2:00:00." % N in bc, bc)
    bc = click("MvpBio")
    six = ("Lord Knight Seyren", "Assassin Cross Eremes", "Whitesmith Harword", "High Priest Magaleta", "Sniper Shecil", "High Wizard Katrinn")
    check("3 Biolab 3: one of the six by name, back in 2:00:00",
          any("[MVP] %s was defeated by %s on lhz_dun03. Back in 2:00:00." % (m, N) in bc for m in six), bc)
    bc = click("MvpNif")
    check("4 the Niflheim invasion: back in 2:13:00", "[MVP] Lord Of Death was defeated by %s on niflheim. Back in 2:13:00." % N in bc, bc)
finally:
    srv("stop")
    open(CONF, "w").write(orig)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
