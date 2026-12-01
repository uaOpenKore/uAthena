#!/usr/bin/env python3
"""defcap_e2e.py <run dir>: armor def above 127 does not wrap negative (S. 2026-12-01, [defcap]).
A Lord Knight in Full Plate, Mirror Shield, Manteau, Boots and Helm, all +99: armor def 28 + refine ~191 = ~219,
which wrapped to -37 in the signed char. Expected: hard def 99 (max_def), the rest turned into soft def."""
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
L = load_lengths(); U, N = "defc01", "DefCap01"
ARMOR = [(2316, 16), (2108, 32), (2506, 4), (2406, 64), (2228, 256)]
def clean():
    sql("DELETE FROM inventory WHERE char_id IN (SELECT c.char_id FROM `char` c JOIN login l ON l.account_id=c.account_id WHERE l.userid='%s')" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', 'dcpw01', 'M', 'a@a.com', 0)" % U)
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,vit,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',4008,99,70,9000,9000,500,500,50,'prontera',150,150,'prontera',150,150)" % (aid, N))
    cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % N))
    for nid, loc in ARMOR:
        sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify,refine) VALUES (%d,%d,1,%d,1,99)" % (cid, nid, loc))
    srv("start"); time.sleep(3)
    s = enter_map(U, "dcpw01", N, log=lambda *a: None); st = Stream(s.map_sock, L)
    s.map_sock.sendall(struct.pack("<H", 0x7d))
    d1 = d2 = None
    for pid, p in st.packets(4):
        if pid == 0xbd: d1, d2 = struct.unpack_from("<hh", p, 24)
        if pid == 0x141 and struct.unpack_from("<I", p, 2)[0] == 45: d1 = struct.unpack_from("<i", p, 6)[0]
    check("hard def is max_def 99, not wrapped negative", d1 == 99, (d1, d2))
    check("the part above 99 went into soft def (> 100)", d2 is not None and d2 > 100, (d1, d2))
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop"); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
