#!/usr/bin/env python3
"""bmtowns_e2e.py <run dir>: a Healer and a Blessing Master in every town that has a Kafra or a town hub (S. 2026-11-29).
A GM warps to every town listed in npc/custom/healers/heal.txt (the maps this stand has) and asks the names
around: a Healer and a Blessing Master must both be there."""
import os, re, struct, subprocess, sys, time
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
U, N, PW = "bmtown01", "BmTown01", "bmtpw01"
heal = open(os.path.join(run, "npc/custom/healers/heal.txt"), "rb").read().decode("cp1251")
towns = [(m, int(x), int(y)) for m, x, y in re.findall(r"^([a-z0-9_]+)(?:\.gat)?,(\d+),(\d+),\d+\t(?:script|duplicate\(Healer\))\tHealer#", heal, re.M)]
removed = set(re.findall(r"Removing map \[ (\S+) \]", open(os.path.join(run, "map.out"), errors="replace").read()))
try:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 99)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,30,10,0,'prontera',150,150,'prontera',150,150)" % (aid, N))
    srv("start"); time.sleep(6)
    removed |= set(re.findall(r"Removing map \[ (\S+) \]", open(os.path.join(run, "map.out"), errors="replace").read()))
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    for m, x, y in towns:
        if m in removed:
            print("skip  %s (no map on this stand)" % m); continue
        chat(s.map_sock, N, "@warp %s %d %d" % (m, x, y))
        pk = list(st.packets(2))
        s.map_sock.sendall(struct.pack("<H", 0x7d))  # LoadEndAck after the map change: the server sends what is around
        pk += list(st.packets(2))
        ids = set(struct.unpack_from("<I", p, 2)[0] for pid, p in pk if pid in (0x78, 0x7c, 0x22a, 0x22b))
        for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
        names = [p[6:30].split(b"\0")[0].decode("latin-1") for pid, p in st.packets(2) if pid == 0x95]
        check("%s: a Healer and a Blessing Master" % m, any(n.startswith("Healer") for n in names)
              and any(n.startswith("Blessing Master") for n in names), names[:12])
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
