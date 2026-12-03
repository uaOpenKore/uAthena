#!/usr/bin/env python3
"""moblook_e2e.py <run dir>: monster looks an old client cannot draw (S. 2026-12-03: in the WoE SE castles the
original client showed 2 chests and 3 monsters, BornRok was right). db/mob_oldclient.txt maps the SE treasure
chests 1938-1946 to the classic Treasure Chest 1324 for a client without the renewal sprites.
arug_cas01 owned, economy 40 -> 12 chests (1943 / 1324 alternating), spawned by npc_test/treas_probe.txt.
 1 the original client standing in the treasure room sees only class 1324 chests
 2 BornRok (renewal sprites) sees the real 1943 ones too"""
import os, re, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
def mapout():
    p = os.path.join(run, "map.out")
    return open(p, errors="replace").read() if os.path.exists(p) else ""
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths()
U, N, PW = "moblook1", "MobLook1", "mlpw01"
def classes(**kw):
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter(**kw)[0] == "ok"
    st = Stream(s.map_sock, L); got = set()
    for pid, p in st.packets(4):
        if pid == 0x78: got.add(struct.unpack_from("<H", p, 14)[0])
        if pid == 0x7c: got.add(struct.unpack_from("<H", p, 20)[0])
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(1)
    return got
def clean():
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
srv("stop")
subprocess.run(["cp", os.path.join(SP, "npc_test", "treas_probe.txt"), os.path.join(run, "e2e_npc", "treas_probe.txt")])
MC = os.path.join(run, "conf", "import", "map_conf.txt")
if "treas_probe.txt" not in open(MC).read():
    open(MC, "a").write("npc: e2e_npc/treas_probe.txt\n")
try:
    clean()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,50,10,400,400,50,50,'arug_cas01',254,366,'prontera',150,150)" % (aid, N))
    sql("REPLACE INTO guild_castle (castle_id, guild_id, economy) VALUES (29, 1, 40)")
    sql("DELETE FROM mapreg WHERE varname IN ('$treasure_arug_cas01','$treasure_day_arug_cas01','$treas_fire')")
    sql("INSERT INTO mapreg (varname,`index`,value) VALUES ('$treas_fire',0,'1')")
    m0 = len(mapout()); srv("start")
    t = time.time()
    while time.time() - t < 60 and "TREASPROBE fired" not in mapout()[m0:]: time.sleep(1)
    old = classes()
    brk = classes(pad13=b"BRK\x01")
    check("1 the original client: the SE chests look like class 1324 only", 1324 in old and not (old & set(range(1938, 1947))), sorted(old))
    check("2 BornRok: the real SE chest class 1943 too", 1943 in brk and 1324 in brk, sorted(brk))
finally:
    srv("stop"); clean()
    sql("UPDATE guild_castle SET guild_id=0, economy=0 WHERE castle_id=29")
    sql("DELETE FROM mapreg WHERE varname IN ('$treasure_arug_cas01','$treasure_day_arug_cas01','$treas_fire')")
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
