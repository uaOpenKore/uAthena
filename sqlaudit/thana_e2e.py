#!/usr/bin/env python3
"""thana_e2e.py <run dir>: the Thanatos Tower boss announces its death in the MVP-timer format (S. 2026-11-30).
The tower's Thanatos Phantom is summoned by the quest (#thanasummon::OnSummon), not spawned, so the map-server's
respawn announce never covered it. Its death runs #Death::OnThanaDead with the killer attached (mob_dead); a
test-only NPC (testnpc/thana_trigger.txt, added to the run dir copy of conf/map_athena.conf for the run) runs that
event for the player who clicks it.
 1 the event broadcasts "[MVP] Thanatos Phantom was defeated by <player> on thana_boss. Back in 2:00:00." """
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
    s = enter_map(U, "thpw01", N, log=lambda *a: None); st = Stream(s.map_sock, L)
    pk = list(st.packets(3))
    ids = set(struct.unpack_from("<I", p, 2)[0] for pid, p in pk if pid in (0x78, 0x7c))
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    names = [(struct.unpack_from("<I", p, 2)[0], p[6:30].split(b"\0")[0]) for pid, p in st.packets(2) if pid == 0x95]
    npc = [i for i, n in names if n.startswith(b"ThanaE2E")]
    s.map_sock.sendall(struct.pack("<HIB", 0x90, npc[0] if npc else 0, 1))
    bc = [p[4:].split(b"\0")[0].decode("latin-1") for pid, p in st.packets(3) if pid == 0x9a]
    check('1 the death broadcasts "[MVP] Thanatos Phantom was defeated by %s on thana_boss. Back in 2:00:00."' % N,
          "[MVP] Thanatos Phantom was defeated by %s on thana_boss. Back in 2:00:00." % N in bc, (npc, bc))
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop")
    open(CONF, "w").write(orig)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
