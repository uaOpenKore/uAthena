#!/usr/bin/env python3
"""lvl9970_e2e.py <run dir>: the max base level is 99, so an item asking for base level 100+ asks for base 99 and
job 70 (S. 2026-11-30). Rosa Shield (2148) wants base level 100:
 1 a Lord Knight 99/70 wears it
 2 a Knight 99/50 cannot (job level below 70)
 3 a Lord Knight 98/70 cannot (base level below 99)"""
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
L = load_lengths()
CH = [("lv9901", "Lv99Job70", 4008, 99, 70), ("lv9902", "Lv99Job50", 7, 99, 50), ("lv9903", "Lv98Job70", 4008, 98, 70)]
def clean():
    for u, n, *_ in CH:
        sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % u)
        sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u); sql("DELETE FROM login WHERE userid='%s'" % u)
try:
    srv("stop"); clean()
    for u, n, cls, bl, jl in CH:
        sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', 'lvpw01', 'M', 'a@a.com', 0)" % u)
        aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % u))
        sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
            "VALUES (%d,0,'%s',%d,%d,%d,9000,9000,500,500,'prontera',150,150,'prontera',150,150)" % (aid, n, cls, bl, jl))
        cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % n))
        sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify) VALUES (%d,2148,1,0,1)" % cid)
    srv("start"); time.sleep(3)
    res = {}
    for u, n, *_ in CH:
        s = enter_map(u, "lvpw01", n, log=lambda *a: None); st = Stream(s.map_sock, L)
        s.map_sock.sendall(struct.pack("<H", 0x7d))
        idx = None
        for pid, p in st.packets(3):
            if pid in (0xa4, 0x295, 0x2d0):  # equipment list: index first per entry
                idx = struct.unpack_from("<H", p, 4)[0]
        s.map_sock.sendall(struct.pack("<HHH", 0xa9, idx or 2, 32))
        r = [p for pid, p in st.packets(2) if pid == 0xaa]
        res[n] = r[0][6] if r else None
        try: s.quit_game(wait=2)
        except Exception: pass
        time.sleep(1)
    check("1 Lord Knight 99/70 wears the base-level-100 shield", res["Lv99Job70"] == 1, res)
    check("2 Knight 99/50 cannot", res["Lv99Job50"] == 0, res)
    check("3 Lord Knight 98/70 cannot", res["Lv98Job70"] == 0, res)
finally:
    srv("stop"); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
