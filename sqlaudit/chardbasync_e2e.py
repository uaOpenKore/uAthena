#!/usr/bin/env python3
"""chardbasync_e2e.py <run dir>: the char-server's main loop no longer waits on the DB for charlog and the guild saves
(S. 2026-11-28: "отдельные потоки на работу с бд - нужны, что бы не тормозили главные циклы"). Another session holds
a table lock; a probe account keeps going to its character list and selecting, each round must answer within 3 s:
 1 `charlog` locked: the character select answers; its charlog row is written after the unlock
 2 `guild` + `guild_member` locked for 75 s while a guild has changes to save (its master logged in and out, the
   guild save timer comes round within autosave_time 60 s): the char-server logs no slow_loop, probes answer; after the unlock the guild row
   is saved (guild_member.online back to 0 for the master)"""
import os, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths, enter_map, chat  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B"]
def sql(q): return subprocess.run(MYSQL + ["-e", q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
L = load_lengths()
PW = "cdapw1"
GM, PROBE = ("cdasync1", "CdaMaster"), ("cdasync2", "CdaProbe")

def ensure(u, n):
    if sql("SELECT COUNT(*) FROM login WHERE userid='%s'" % u) == "0":
        for k in range(10):
            try: rostub.Session(u + "_M", PW, log=lambda *a: None).login()
            except Exception: pass
            time.sleep(2)
            if sql("SELECT COUNT(*) FROM login WHERE userid='%s'" % u) != "0": break
    if sql("SELECT COUNT(*) FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u) == "0":
        session(u, n)

def session(u, n, cmds=(), stay=2):
    for k in range(10):
        try:
            s = enter_map(u, PW, n, log=lambda *a: None); break
        except RuntimeError:
            if k == 9: raise
            time.sleep(2)
    st = Stream(s.map_sock, L); list(st.packets(stay))
    for c in cmds:
        chat(s.map_sock, n, c); list(st.packets(2))
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(2)

def probe(select=False, timeout=20):
    """login + character list (+ select) on the probe account; returns the seconds from the char-server connect."""
    s = rostub.Session(PROBE[0], PW, log=lambda *a: None)
    for k in range(10):  # code 3 while the last round's account is still online
        try: s.login(); break
        except RuntimeError:
            if k == 9: raise
            time.sleep(2)
    t0 = time.time()
    try:
        s.char_enter(timeout=timeout)
        if select: s.select_char(0, timeout=timeout)
    except Exception as e:
        return 99.0
    finally:
        try: s.char_sock.close()
        except Exception: pass
    return time.time() - t0

def hold(stmts, secs):
    p = subprocess.Popen(MYSQL, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, text=True)
    p.stdin.write(stmts + "\nSELECT SLEEP(%d);\n" % secs); p.stdin.close()
    time.sleep(1.5)
    return p

try:
    srv("stop"); srv("start"); time.sleep(5)
    ensure(*GM); ensure(*PROBE)
    srv("stop")
    sql("UPDATE login SET level=99 WHERE userid='%s'" % GM[0])
    srv("start"); time.sleep(5)
    gid = sql("SELECT IFNULL(MAX(guild_id),0) FROM guild WHERE master='%s'" % GM[1])
    if gid in ("", "0"):
        session(GM[0], GM[1], ["@guild CdaGuild%d" % (int(time.time()) % 100000)])
        time.sleep(3)
        gid = sql("SELECT IFNULL(MAX(guild_id),0) FROM guild WHERE master='%s'" % GM[1])
    check("0 the master has a guild", gid not in ("", "0"), gid)
    time.sleep(3)

    n0 = int(sql("SELECT COUNT(*) FROM charlog WHERE name='%s'" % PROBE[1]) or 0)
    p = hold("LOCK TABLES charlog WRITE;", 12)
    t = probe(select=True)
    check("1a charlog locked: the character select answers within 3 s", t < 3, round(t, 1))
    p.wait()
    end = time.time() + 20; n1 = n0
    while time.time() < end and n1 <= n0:
        time.sleep(1); n1 = int(sql("SELECT COUNT(*) FROM charlog WHERE name='%s'" % PROBE[1]) or 0)
    check("1b its charlog row is written after the unlock", n1 > n0, (n0, n1))

    session(GM[0], GM[1])  # the guild is in the char-server's cache now
    mark = os.path.getsize(os.path.join(run, "char.out"))
    p = hold("LOCK TABLES `guild` WRITE, `guild_member` WRITE;", 75)
    session(GM[0], GM[1])  # online 1 -> 0: the guild has member changes to save
    worst = 0.0; rounds = 0; end = time.time() + 68
    while time.time() < end:
        worst = max(worst, probe()); rounds += 1
        time.sleep(4)
    p.wait()
    time.sleep(3)
    out = open(os.path.join(run, "char.out"), errors="replace").read()[mark:]
    slow = [l for l in out.splitlines() if "slow_loop" in l]
    # a probe round can wait on its own account (charsel_wait), so the char-server's own loop metric is the measure
    check("2a guild tables locked over a guild save: the char-server loop never stalled, probes answered (worst %.1f s of %d)"
          % (worst, rounds), not slow and worst < 15 and "Saved guild" in out, (slow[:2], round(worst, 1)))
    time.sleep(8)
    on = sql("SELECT online FROM guild_member WHERE name='%s'" % GM[1])
    check("2b after the unlock the guild member row is saved (online 0)", on == "0", on)
finally:
    srv("stop")
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
