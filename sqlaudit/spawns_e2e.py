#!/usr/bin/env python3
"""spawns_e2e.py <run dir> <mobs_uaro file>...: ported spawn files (S. 2026-11-29: brasilis, manuk, splendide,
bifrost, dewata, dicastes, eclage, malaya, malangdo had no monsters).
 0 the map-server loads the files without errors (maps this stand has no .gat for are listed, not checked)
 1 every spawn group of the files is on its map (@mobsearch <id> counts at least the spawned amount)"""
import os, re, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths, enter_map, chat  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]; FILES = sys.argv[2:]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
def mapout(): return open(os.path.join(run, "map.out"), errors="replace").read()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths()
U, N, PW = "spawngm01", "SpawnGm01", "sgpw01"
want = {}
for f in FILES:
    for l in open(os.path.join(run, "npc/mobs_uaro", f)):
        c = l.rstrip("\n").split("\t")
        if len(c) == 4 and c[1] == "monster":
            a = c[3].split(","); k = (c[0].split(",")[0], int(a[0]))
            want[k] = want.get(k, 0) + int(a[1])
def lines(pk): return [p[4:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0x8e]
try:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 99)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,30,10,500,500,50,50,'prontera',150,150,'prontera',150,150)" % (aid, N))
    m0 = len(mapout()); srv("start"); time.sleep(8)
    out = mapout()[m0:]
    removed = set(re.findall(r"Removing map \[ (\S+) \]", out))
    bad = [l for l in out.splitlines() if any(f in l for f in FILES) and ("Error" in l or "Warning" in l)]
    nomap = sorted(set(m for m, _ in want) & removed)
    check("0 the files load without errors", not bad, bad[:4])
    if nomap: print("      not on this stand (no .gat): " + " ".join(nomap))
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    short, n_ok = [], 0
    for (m, mid), n in sorted(want.items()):
        if m in removed: continue
        chat(s.map_sock, N, "@warp %s 100 100" % m); list(st.packets(1.2))
        s.map_sock.sendall(struct.pack("<H", 0x7d)); list(st.packets(0.8))
        chat(s.map_sock, N, "@mobsearch %d" % mid)
        got = [l for l in lines(st.packets(1.5)) if not l.startswith("Mob Search") and not l.startswith(N)]
        if len(got) < n: short.append((m, mid, n, len(got)))
        else: n_ok += 1
    check("1 every spawn group is on its map (%d checked)" % n_ok, not short, short[:6])
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
