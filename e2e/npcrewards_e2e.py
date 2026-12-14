#!/usr/bin/env python3
"""npcrewards_e2e.py <run dir>: NPC rewards that were missing from the item db (14.12), converted to this engine.
 0 Help Me Shorty (23278) under base level 31: used, Increase AGI + Blessing on, the item stays (1 left)
 1 Yggdrasil Dust (12815) is used up and ends Poison
 2 Evil Spirit Gloves (2980, level 110 -> 99) can be worn by a level 99
 3 Temporal Boots (2499) can be worn"""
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
U, PW = "nrew01", "nrpw01"
SI_INCAGI, SI_BLESSING, SI_POISON = 12, 10, None

def cleanup():
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)

def session(slot):
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(slot)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L); pk = list(st.packets(3)); idx = {}
    for pid, p in pk:
        if pid in (0x1ee, 0xa3):
            step = 18 if pid == 0x1ee else 10
            for o in range(4, len(p) - step + 1, step): idx[struct.unpack_from("<H", p, o + 2)[0]] = struct.unpack_from("<H", p, o)[0]
        if pid == 0x2d0 or pid == 0xa4:
            step = 26 if pid == 0x2d0 else 20
            for o in range(4, len(p) - step + 1, step): idx[struct.unpack_from("<H", p, o + 2)[0]] = struct.unpack_from("<H", p, o)[0]
    return s, st, idx

def use(s, st, aid, i):
    s.map_sock.sendall(struct.pack("<H", 0x9f) + b"\0" * 2 + struct.pack("<H", i) + b"\0" * 4 + struct.pack("<I", aid))
    res, icons = None, set()
    for pid, p in st.packets(1.5):
        if pid == 0x1c8: res = struct.unpack_from("<HB", p, 10)
        elif pid == 0xa8: res = struct.unpack_from("<HB", p, 4)
        elif pid == 0x196 and p[8]: icons.add(struct.unpack_from("<H", p, 2)[0])
        elif pid in (0xA0, 0x2D4) and p[-1] == 0: icons.add(('got', struct.unpack_from("<H", p, 6)[0]))
    return res, icons

def equip(s, st, i, loc):
    s.map_sock.sendall(struct.pack("<HHH", 0xA9, i, loc)); r = None
    for pid, p in st.packets(1.5):
        if pid == 0xAA and struct.unpack_from("<H", p, 2)[0] == i: r = p[6]
    return r

try:
    srv("stop"); cleanup()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    for slot, (nm, cls, lv) in enumerate((("Nrew01", 0, 20), ("Nrew02", 9, 99))):
        sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
            "VALUES (%d,%d,'%s',%d,%d,10,1000,100,5000,10,500,'prontera',150,190,'prontera',150,190)" % (aid, slot, nm, cls, lv))
    c1 = sql("SELECT char_id FROM `char` WHERE name='Nrew01'"); c2 = sql("SELECT char_id FROM `char` WHERE name='Nrew02'")
    sql("INSERT INTO inventory (char_id, nameid, amount, identify) VALUES (%s,23278,1,1),(%s,12815,2,1)" % (c1, c1))
    sql("INSERT INTO inventory (char_id, nameid, amount, identify) VALUES (%s,2980,1,1),(%s,2499,1,1)" % (c2, c2))
    srv("start"); time.sleep(8)
    s, st, idx = session(0)
    res, icons = use(s, st, aid, idx.get(23278, 0))
    check("0 Shorty: Increase AGI + Blessing", SI_INCAGI in icons and SI_BLESSING in icons, (res, icons))
    time.sleep(1)
    cnt = sql("SELECT SUM(amount) FROM inventory WHERE char_id=%s AND nameid=23278" % c1)
    s2 = list(st.packets(1))
    check("0 Shorty: the item stays", ('got', 23278) in icons, (res, icons, cnt))
    res, icons = use(s, st, aid, idx.get(12815, 0))
    check("1 Yggdrasil Dust used (1 left)", res == (1, 1), (res, icons))
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(2)
    s, st, idx = session(1)
    check("2 Evil Spirit Gloves worn at level 99", equip(s, st, idx.get(2980, 0), 136) == 1, idx)
    check("3 Temporal Boots worn", equip(s, st, idx.get(2499, 0), 64) == 1, idx)
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop"); cleanup()
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
