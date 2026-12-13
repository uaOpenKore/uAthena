#!/usr/bin/env python3
"""syrup_e2e.py <run dir>: the Advanced Potion Merchant syrups 11621-11624 can be drunk (report 13.12).
Their item_db2 rows had an empty Upper/Gender column -> class_upper 0 -> pc_isUseitem refused them,
the client got 0xa8 with amount 0 and the item stayed.
 0 an Alchemist 91 drinks a White Syrup: 0x1c8 ok=1, 2 left of 3
 1 each of Red / Yellow / Blue Syrup is used too
 2 the DB: one of each is gone"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/e2e/tools")
import rostub  # noqa: E402
from elemark_e2e import Stream, load_lengths  # noqa: E402
SP = SCR + "/e2e/tools"
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-uragnarok", "-pragnarok", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run(["bash", os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
U, N, PW = "syrup01", "Syrup01", "sypw01"
SYRUPS = (11623, 11621, 11622, 11624)  # White first: the reported one

def cleanup():
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)

try:
    srv("stop"); cleanup()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',18,91,50,1000,100,5000,10,500,'prontera',150,190,'prontera',150,190)" % (aid, N))
    cid = sql("SELECT char_id FROM `char` WHERE name='%s'" % N)
    for nid in SYRUPS:
        sql("INSERT INTO inventory (char_id, nameid, amount, identify) VALUES (%s, %d, 3, 1)" % (cid, nid))
    srv("start"); time.sleep(8)
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L); pk = list(st.packets(3))
    idx = {}  # nameid -> inventory index, from the item list (0x1ee / 0xa3 stackables)
    for pid, p in pk:
        if pid in (0x1ee, 0xa3):
            step = 18 if pid == 0x1ee else 10
            for o in range(4, len(p) - step + 1, step):
                idx[struct.unpack_from("<H", p, o + 2)[0]] = struct.unpack_from("<H", p, o)[0]
    res = {}
    for nid in SYRUPS:
        if nid not in idx: res[nid] = None; continue
        # packet_ver 22 useitem: 0x9f, index at 4, account id at 10
        s.map_sock.sendall(struct.pack("<H", 0x9f) + b"\0" * 2 + struct.pack("<H", idx[nid]) + b"\0" * 4 + struct.pack("<I", aid))
        res[nid] = None
        for pid, p in st.packets(1.5):
            if pid == 0x1c8: res[nid] = struct.unpack_from("<HB", p, 10)  # (amount left, ok)
            elif pid == 0xa8: res[nid] = struct.unpack_from("<HB", p, 4)  # refused: (0, 0)
    check("0 an Alchemist 91 drinks a White Syrup: ok=1, 2 left", res.get(11623) == (2, 1), (idx, res))
    check("1 Red / Yellow / Blue Syrup used too", all(res.get(n) == (2, 1) for n in SYRUPS[1:]), res)
    try: s.quit_game(wait=2)
    except Exception: pass
    srv("stop")
    left = sql("SELECT GROUP_CONCAT(amount ORDER BY nameid) FROM inventory WHERE char_id=%s" % cid)
    check("2 the DB: one of each is gone", left == "2,2,2,2", left)
finally:
    srv("stop"); cleanup()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
