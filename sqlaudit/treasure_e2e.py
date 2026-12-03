#!/usr/bin/env python3
"""treasure_e2e.py <run dir>: castle treasure chests (S. 2026-12-03 "сундуки в замках не восстановились").
prtg_cas01 (classic, castle 15) and arug_cas01 (WoE SE, castle 29) owned, economy 40 -> 40/5+4 = 12 chests each.
 1 the daily spawn (TreasSpawn::OnClock0016 / Manager#aru01_02::OnClock0001) puts 12 chests in each castle
 2 after a restart the unopened chests are back (classic: OnInit + $boxNumPt01, SE: OnAgitInit2 + $treasure_arug_cas01)
 3 SE: 00:01 did not run today (no $treasure_day_arug_cas01 = today, as after the 03.12 deploy): a start brings today's 12
 4 SE: today's chests all opened ($treasure_day = today, $treasure 0): a restart brings none"""
import os, re, subprocess, sys, time
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
def mapout(): return open(os.path.join(run, "map.out"), errors="replace").read()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def probe(kind, m0, wait=25):
    t = time.time()
    while time.time() - t < wait:
        m = re.findall(r"TREASPROBE %s pt01=(\d+) ar01=(\d+) box=(-?\d+) tr=(-?\d+)" % kind, mapout()[m0:])
        if m: return tuple(int(x) for x in m[-1])
        time.sleep(1)
    return None
srv("stop")
subprocess.run(["cp", os.path.join(SP, "npc_test", "treas_probe.txt"), os.path.join(run, "e2e_npc", "treas_probe.txt")])
MC = os.path.join(run, "conf", "import", "map_conf.txt")
if "treas_probe.txt" not in open(MC).read():
    open(MC, "a").write("npc: e2e_npc/treas_probe.txt\n")
try:
    for c in (15, 29):
        sql("REPLACE INTO guild_castle (castle_id, guild_id, economy) VALUES (%d, 1, 40)" % c)
    sql("DELETE FROM mapreg WHERE varname IN ('$boxNumPt01','$treasure_arug_cas01','$treas_fire')")
    sql("INSERT INTO mapreg (varname,`index`,value) VALUES ('$treas_fire',0,'1')")
    m0 = len(mapout()); srv("start")
    r = probe("fired", m0, 60)
    check("1 the daily spawn: 12 chests in prtg_cas01 and in arug_cas01", r and r[0] == 12 and r[1] == 12, r)
    srv("stop")
    m0 = len(mapout()); srv("start")
    r = probe("start", m0, 60)
    check("2 after a restart: 12 chests in prtg_cas01 and in arug_cas01", r and r[0] == 12 and r[1] == 12, r)
    srv("stop")
    sql("DELETE FROM mapreg WHERE varname IN ('$treasure_arug_cas01','$treasure_day_arug_cas01')")
    m0 = len(mapout()); srv("start")
    r = probe("start", m0, 60)
    check("3 SE, 00:01 missed today: 12 chests in arug_cas01 after a start", r and r[1] == 12, r)
    srv("stop")
    sql("DELETE FROM mapreg WHERE varname IN ('$treasure_arug_cas01')")
    m0 = len(mapout()); srv("start")
    r = probe("start", m0, 60)
    check("4 SE, today's chests all opened: none after a restart", r and r[1] == 0, r)
finally:
    srv("stop")
    for c in (15, 29):
        sql("UPDATE guild_castle SET guild_id=0, economy=0 WHERE castle_id=%d" % c)
    sql("DELETE FROM mapreg WHERE varname IN ('$boxNumPt01','$treasure_arug_cas01','$treasure_day_arug_cas01','$treas_fire')")
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
