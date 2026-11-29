#!/usr/bin/env python3
"""partysd_e2e.py <run dir>: a party keeps no pointer to a session freed before it was authed (S. 2026-11-29:
map1 SIGSEGV in party_send_xy_timer_sub at party.c:668, p->data[i].sd pointing at a freed session).
Run the map-server built with -fsanitize=address -DBCHECK (no memory manager) to see the use-after-free.
PsdA, PsdB, PsdC are in one party. PsdA and PsdC play; PsdB enters the map while the login-server is stopped
(SIGSTOP), so its account_reg2 never comes and it stays unauthed (pc_authok done, state.auth 0). PsdC leaves the
party: the char-server sends the party info to the map (mapif_party_info -1), which used to take PsdB's unauthed
session into p->data[].sd. PsdB's connection drops: map_quit frees it through the !auth path, without
party_send_logout. The party xy timer (every second) then read the freed session.
 1 after PsdB's session is freed the map-server lives 5 s with no AddressSanitizer report
 2 PsdA still gets party updates: PsdB logs in properly afterwards and PsdA sees its position (0x107)"""
import os, signal, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths, enter_map  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
def mapout(): return open(os.path.join(run, "map.out"), errors="replace").read()
def pid_of(name):
    for p in subprocess.run(["pgrep", "-f", "^\\./%s-server_sql" % name], stdout=subprocess.PIPE, text=True).stdout.split():
        if os.readlink("/proc/%s/cwd" % p) == run: return int(p)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths()
PW = "psdpw01"
USERS = [("psda01", "PsdA"), ("psdb01", "PsdB"), ("psdc01", "PsdC")]
def cleanup():
    for u, n in USERS:
        sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u)
        sql("DELETE FROM login WHERE userid='%s'" % u)
    sql("DELETE FROM party WHERE name='PsdParty'")
lpid = None
try:
    srv("stop"); cleanup()
    sql("INSERT INTO party (name, exp, item, leader_id, leader_char) VALUES ('PsdParty', 0, 0, 0, 0)")
    pid = int(sql("SELECT party_id FROM party WHERE name='PsdParty'"))
    cids = {}
    for u, n in USERS:
        sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (u, PW))
        aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % u))
        sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,party_id,last_map,last_x,last_y,save_map,save_x,save_y) "
            "VALUES (%d,0,'%s',0,30,10,%d,'prontera',150,150,'prontera',150,150)" % (aid, n, pid))
        cids[n] = (aid, int(sql("SELECT char_id FROM `char` WHERE name='%s'" % n)))
    sql("UPDATE party SET leader_id=%d, leader_char=%d WHERE party_id=%d" % (cids["PsdA"][0], cids["PsdA"][1], pid))
    m0 = len(mapout())
    srv("start"); time.sleep(8)
    a = enter_map("psda01", PW, "PsdA", log=lambda *x: None); sta = Stream(a.map_sock, L); list(sta.packets(1))
    c = enter_map("psdc01", PW, "PsdC", log=lambda *x: None); stc = Stream(c.map_sock, L); list(stc.packets(1))
    b = rostub.Session("psdb01", PW, log=lambda *x: None); b.login(); b.char_enter(); b.select_char(0)
    lpid = pid_of("login"); os.kill(lpid, signal.SIGSTOP)   # the account_reg2 request of PsdB's login waits
    r = b.map_enter(timeout=8)
    time.sleep(1)
    c.map_sock.sendall(struct.pack("<H", 0x100)); list(stc.packets(1.5))   # PsdC leaves: the party info goes out
    b.kill_map(); time.sleep(1.5)                                             # PsdB is freed while unauthed
    try: list(sta.packets(5))
    except (ConnectionError, OSError): pass  # the map-server died
    time.sleep(1)
    out = mapout()[m0:]
    asan = [l for l in out.splitlines() if "AddressSanitizer" in l or "SUMMARY:" in l]
    alive = pid_of("map") is not None
    check("1 PsdB freed before its auth: the map-server lives 5 s, no use-after-free (%s)" % r[0], alive and not asan, (alive, asan[:3]))
    os.kill(lpid, signal.SIGCONT); lpid = None
    if alive:
        time.sleep(2)
        b2 = enter_map("psdb01", PW, "PsdB", log=lambda *x: None)
        pk = list(sta.packets(4))
        seen = [p for pid_, p in pk if pid_ == 0x107 and struct.unpack_from("<I", p, 2)[0] == cids["PsdB"][0]]
        check("2 PsdB logs in properly: PsdA gets its party position (0x107)", bool(seen), [hex(x) for x, _ in pk][:15])
        for s in (b2, a, c):
            try: s.quit_game(wait=1)
            except Exception: pass
finally:
    if lpid:
        try: os.kill(lpid, signal.SIGCONT)
        except Exception: pass
    srv("stop"); cleanup()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
