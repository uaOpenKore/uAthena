#!/usr/bin/env python3
"""rid2sd_e2e.py <run dir>: a script error without an attached player names its NPC in the [Error] line itself
(S. 2026-12-01: the Discord relay showed 'player not attached' / '#gl_lang' errors with no hint which NPC).
 1 the get_val error carries "(NPC 'RidTest' at prontera 150,150)"
 2 the script_rid2sd error carries it too
Test NPC testnpc/rid2sd_test.txt (OnInit reads #gl_lang and Zeny), added to the run dir's map conf."""
import os, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
CONF = os.path.join(run, "conf/map_athena.conf")
orig = open(CONF).read()
try:
    srv("stop")
    open(CONF, "w").write(orig + ("" if orig.endswith("\n") else "\n") + "npc: %s/testnpc/rid2sd_test.txt\n" % SCR)
    m0 = os.path.getsize(os.path.join(run, "map.out"))
    srv("start"); time.sleep(8)
    out = open(os.path.join(run, "map.out"), errors="replace").read()[m0:]
    errs = [l for l in out.splitlines() if "player not attached" in l or "cannot access player variable" in l]
    tag = "(NPC 'RidTest' at prontera 150,150)"
    check("1 get_val names the NPC", any("cannot access player variable '#gl_lang'" in l and tag in l for l in errs), errs[:3])
    check("2 script_rid2sd names the NPC", any("player not attached" in l and tag in l for l in errs), errs[:3])
finally:
    srv("stop"); open(CONF, "w").write(orig)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
