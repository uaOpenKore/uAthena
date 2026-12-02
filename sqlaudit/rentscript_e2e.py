#!/usr/bin/env python3
"""rentscript_e2e.py <run dir>: NPC item commands can't take apart or use up a rented item (S. 2026-12-02:
"що буде якщо орендну річ з картою до кард ремувера віднесу?"). The card remover gave the renter the owner's
real cards and re-created the item without its rental end (a permanent copy); delequip-based enchanters and
card separators, and delitem/delitem2 hand-ins, did the same kind of thing.
A worn rented Knife (expires tomorrow) with a Poring Card; each NPC is clicked once:
 1 countitem / countitem2 do not count the rented knife (0 0)
 2 successremovecards: refused with a message, the script stops ("after" never shows)
 3 failedremovecards (type 2: cards back, item gone): refused the same way
 4 delequip: refused
 5 delitem 1201,1 / delitem2: refused (nothing else matches)
 6 the knife is still there, worn, with its card and its end; no Poring Card came out"""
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
U, N, PW = "rentsc01", "RentScript01", "rspw01"
CONF = os.path.join(run, "conf/map_athena.conf")
LINE = "npc: %s/testnpc/rent_script.txt\n" % SP
SPAWN = (0x78, 0x7c, 0x22a, 0x22b, 0x7f9, 0x857, 0x858, 0x915, 0x9dd, 0x9fe, 0x9ff)
def clean():
    sql("DELETE FROM inventory WHERE char_id IN (SELECT c.char_id FROM `char` c JOIN login l ON l.account_id=c.account_id WHERE l.userid='%s')" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def click(name):
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, load_lengths())
    s.map_sock.sendall(struct.pack("<H", 0x7d))
    ids = set()
    for pid, p in st.packets(3):
        if pid in SPAWN: ids.add(struct.unpack_from("<I", p, 2 if pid in (0x78, 0x7c, 0x22a, 0x22b) else 4)[0])
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    nid = 0
    for pid, p in st.packets(2):
        if pid == 0x95 and p[6:30].split(b"\0")[0] == name.encode(): nid = struct.unpack_from("<I", p, 2)[0]
    s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1)); pk = list(st.packets(2))
    s.map_sock.sendall(struct.pack("<HI", 0x146, nid)); pk += list(st.packets(2))
    try: s.quit_game(wait=2)
    except Exception: pass
    mes = [p[8:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0xb4]
    chat = [p[4:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0x8e]
    return mes, chat, nid
orig = open(CONF).read()
try:
    srv("stop"); clean()
    open(CONF, "w").write(orig + LINE)
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,str,agi,vit,`int`,dex,luk,last_map,last_x,last_y,save_map,save_x,save_y)"
        " VALUES (%d,0,'%s',1,50,10,9,9,9,9,9,9,'prontera',152,147,'prontera',152,147)" % (aid, N))
    cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % N))
    end = int(time.time()) + 86400
    sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify,card0,expire_time) VALUES (%d,1201,1,2,1,4001,%d)" % (cid, end))
    srv("start"); time.sleep(3)
    click("-")  # warm-up: the first login's own dialogs (NPC language question) must not take the first click
    res = {n: click(n) for n in ("RentUncard", "RentFailUncard", "RentDelequip", "RentDelitem", "RentDelitem2")}
    msg = "Rented items can't be used here."
    m, c, nid = res["RentUncard"]
    check("1 countitem / countitem2 skip the rented knife", m[:1] == ["cnt 0 0"], (m, nid))
    check("2 successremovecards refused, the script stops", "after" not in m and msg in c, (m, c))
    for k, n in (("RentFailUncard", "3 failedremovecards"), ("RentDelequip", "4 delequip"), ("RentDelitem", "5 delitem"), ("RentDelitem2", "5 delitem2")):
        m, c, nid = res[k]
        check(n + " refused, the script stops", nid and "after" not in m and msg in c, (m, c, nid))
    srv("stop")
    inv = sql("SELECT nameid, equip, card0, expire_time FROM inventory WHERE char_id=%d ORDER BY nameid" % cid)
    check("6 the knife is intact: worn, with its card and end; no card came out", inv == "1201\t2\t4001\t%d" % end, inv)
finally:
    srv("stop"); open(CONF, "w").write(orig); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
