#!/usr/bin/env python3
"""enchanter_e2e.py <run dir>: the random Enchanter (npc/merchants/enchanter.txt, forum tid=254, S. 2026-12-02).
The character stands next to Enchanter#prt (prt_in 62,58); each step sets the inventory in the DB, talks, checks the DB.
 1 the menu lists only enchantable items: a worn Cotton Shirt, a Knife [3], an Orcish Sword (MVP equipment is
   allowed since S. 2026-12-04); not a forged Knife, a rented Shirt, an unidentified Shirt
 2 Cotton Shirt (no slots, worn): cell 1 -> a stone of the armor pool, low strength, in the 4th card cell;
   100,000 zeny taken; the shirt stays worn, refine +4 and nothing else changes
 3 cell 2 (300,000, 70%): tried until it works; each try costs 300,000; the stone is mid strength, in the 3rd
   card cell, a different bonus than cell 1
 4 Knife [3]: one hidden cell; once it has a stone the knife is no longer listed for enchanting
 5 re-roll of the shirt's cell 1 (100,000, always): the 4th card cell gets another low stone, not the cell-2 bonus
 6 an Apprentice stone (VIT +2, 4741) in the 4th cell counts as cell 1: the next enchant goes into cell 2, and
   the new bonus is never VIT
 7 not enough zeny: nothing taken, nothing changed
 8 a big inventory (120 more shirts): the menu still opens (prod 03.12 "run_script: infinity loop", the scan of every
   item x the ban list went over check_gotocount 2048 -> freeloop)"""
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
U, N, PW = "ench02", "Enchanter02", "enpw02"
SPAWN = (0x78, 0x7c, 0x22a, 0x22b, 0x7f9, 0x857, 0x858, 0x915, 0x9dd, 0x9fe, 0x9ff)
# the pools: lib/ench_pool.py (the generator of the stones), keys = (id - 8000) // 3
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "lib"))
import ench_pool  # noqa: E402
POOL_A = {i for i, p in enumerate(ench_pool.P) if "A" in p[5]}
POOL_W = {i for i, p in enumerate(ench_pool.P) if "W" in p[5]}
VIT = [p[0] for p in ench_pool.P].index("VIT")
LAST = 8000 + 3 * len(ench_pool.P) - 1

def talk(choices):
    """log in, click Enchanter#prt, answer menus from choices; returns (dialog lines, menus seen)"""
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, load_lengths())
    s.map_sock.sendall(struct.pack("<H", 0x7d))
    ids = set()
    for pid, p in st.packets(3):
        if pid in SPAWN: ids.add(struct.unpack_from("<I", p, 2 if pid in (0x78, 0x7c, 0x22a, 0x22b) else 4)[0])
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    nid = 0
    for pid, p in st.packets(2):
        if pid == 0x95 and p[6:30].split(b"\0")[0].startswith(b"Enchanter"): nid = struct.unpack_from("<I", p, 2)[0]
    lines, menus, q = [], [], list(choices)
    if nid:
        s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
        for _ in range(60):
            got = list(st.packets(1.5))
            if not got: break
            done = False
            for pid, p in got:
                if pid == 0xb4: lines.append(p[8:].split(b"\0")[0].decode("latin-1"))
                elif pid == 0xb5: s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
                elif pid == 0xb7:
                    menus.append(p[8:].split(b"\0")[0].decode("latin-1").split(":"))
                    c = q.pop(0) if q else 255
                    if isinstance(c, str):  # pick the entry by its text (the item order follows the DB row ids)
                        c = next((k + 1 for k, e in enumerate(menus[-1]) if c in e), 255)
                    s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, c))
                elif pid == 0xb6: s.map_sock.sendall(struct.pack("<HI", 0x146, nid)); done = True
            if done: break
        list(st.packets(1))
    try: s.quit_game(wait=2)
    except Exception: pass
    return lines, menus, nid

def clean():
    sql("DELETE FROM inventory WHERE char_id IN (SELECT c.char_id FROM `char` c JOIN login l ON l.account_id=c.account_id WHERE l.userid='%s')" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def inv(cid):
    r = sql("SELECT id,nameid,equip,refine,card0,card1,card2,card3 FROM inventory WHERE char_id=%d ORDER BY id" % cid)
    return [tuple(int(x) for x in l.split("\t")) for l in r.split("\n") if l]
def zeny(cid): return int(sql("SELECT zeny FROM `char` WHERE char_id=%d" % cid))
def setz(cid, z):
    srv("stop"); sql("UPDATE `char` SET zeny=%d WHERE char_id=%d" % (z, cid)); srv("start"); time.sleep(7)
def state(cid):
    """the char-server writes asynchronously and caches: read the DB with the servers stopped"""
    srv("stop"); r = (inv(cid), zeny(cid)); srv("start"); time.sleep(7); return r
def shirt(i): return next((r for r in i if r[1] == 2301 and r[3] == 4), None)   # the +4 one (rows are re-inserted on change)
def knife(i): return next((r for r in i if r[1] == 1201 and r[4] != 255), None)
def key(st): return (st - 8000) // 3 if 8000 <= st <= LAST else -1
def tier(st): return (st - 8000) % 3

try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,str,agi,vit,`int`,dex,luk,zeny,last_map,last_x,last_y,save_map,save_x,save_y)"
        " VALUES (%d,0,'%s',1,50,10,9,9,9,9,9,9,0,'prt_in',62,61,'prt_in',62,61)" % (aid, N))
    cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % N))
    end = int(time.time()) + 86400
    sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify,refine) VALUES (%d,2301,1,16,1,4)" % cid)        # worn shirt +4
    sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify) VALUES (%d,1201,1,0,1)" % cid)                  # Knife [3]
    sql("INSERT INTO inventory (char_id,nameid,amount,identify,card0,card1) VALUES (%d,1201,1,1,255,%d)" % (cid, 1))  # forged knife
    sql("INSERT INTO inventory (char_id,nameid,amount,identify,expire_time) VALUES (%d,2301,1,1,%d)" % (cid, end))    # rented shirt
    sql("INSERT INTO inventory (char_id,nameid,amount,identify) VALUES (%d,2301,1,0)" % cid)                          # unidentified shirt
    sql("INSERT INTO inventory (char_id,nameid,amount,identify) VALUES (%d,1124,1,1)" % cid)                          # Orcish Sword: MVP only, enchantable
    srv("start"); time.sleep(7)
    talk([4])  # warm-up: the first login's own dialogs
    # 1 the menu
    setz(cid, 10000000)
    lines, menus, nid = talk([1, 255])
    m = menus[1] if len(menus) > 1 else []
    check("1 enchant menu: the worn shirt, the knife and the MVP sword", nid and m[:-1] == ["(worn) +4 Cotton Shirt", "Knife [3]", "Orcish Sword"], (nid, menus, lines))
    # 2 cell 1 on the worn shirt
    z0 = state(cid)[1]
    lines, menus, nid = talk([1, "Cotton Shirt", 1])
    i, z = state(cid)
    sh = shirt(i)
    check("2 shirt cell 1: a low armor stone in the 4th cell, 100,000 taken, still worn, +4",
          key(sh[7]) in POOL_A and tier(sh[7]) == 0 and sh[4:7] == (0, 0, 0) and sh[2] == 16 and sh[3] == 4 and z == z0 - 100000,
          (sh, z0, z, lines[-3:]))
    k1 = key(sh[7])
    # 3 cell 2 until it works
    tries = 0
    z0 = state(cid)[1]
    while tries < 15:
        lines, menus, nid = talk([1, "Cotton Shirt", 1])
        tries += 1
        if "Done! The new enchantment:" in lines: break
    i, z = state(cid)
    sh = shirt(i)
    check("3 shirt cell 2 after %d tries: mid stone in the 3rd cell, another bonus, 300,000 a try" % tries,
          key(sh[6]) in POOL_A and tier(sh[6]) == 1 and key(sh[6]) != k1 and key(sh[7]) == k1 and z == z0 - 300000 * tries, (sh, z0 - z, lines[-3:]))
    k2 = key(sh[6])
    # 4 the knife: one cell
    lines, menus, nid = talk([1, "Knife", 1])
    i = state(cid)[0]
    kn = knife(i)
    lines2, menus2, nid2 = talk([1, 255])
    m = menus2[1] if len(menus2) > 1 else []
    check("4 knife [3]: a low weapon stone in the 4th cell; then it is no longer listed",
          key(kn[7]) in POOL_W and tier(kn[7]) == 0 and kn[4:7] == (0, 0, 0) and "Knife [3]" not in m, (kn, m))
    # 5 re-roll shirt cell 1
    z0 = state(cid)[1]; old = k1
    for _ in range(4):  # a re-roll may draw the same bonus again: try a few times
        lines, menus, nid = talk([2, "Cotton Shirt", 1, 1])
        i, z = state(cid)
        if key(shirt(i)[7]) != old: break
    sh = shirt(i)
    check("5 re-roll cell 1: a low stone of another bonus than cell 2, 100,000 a try, cell 2 kept",
          key(sh[7]) in POOL_A and tier(sh[7]) == 0 and key(sh[7]) != k2 and key(sh[6]) == k2 and (z0 - z) % 100000 == 0 and z < z0, (sh, z0 - z))
    # 6 an Apprentice VIT stone counts as cell 1
    srv("stop")
    sql("UPDATE inventory SET card0=0,card1=0,card2=0,card3=4741 WHERE char_id=%d AND nameid=2301 AND equip=16" % cid)
    srv("start"); time.sleep(7)
    for _ in range(15):
        lines, menus, nid = talk([1, "Cotton Shirt", 1])
        if "Done! The new enchantment:" in lines: break
    i = state(cid)[0]
    sh = shirt(i)
    check("6 Apprentice stone = cell 1: the next enchant is cell 2 (mid), never VIT",
          sh[7] == 4741 and key(sh[6]) in POOL_A and tier(sh[6]) == 1 and key(sh[6]) != VIT, sh)
    # 7 no zeny
    setz(cid, 1000)
    before = state(cid)[0]
    lines, menus, nid = talk([1, "Cotton Shirt", 1])
    after, z = state(cid)
    check("7 not enough zeny: nothing taken or changed", z == 1000 and before == after and "You don't have enough zeny." in lines, (z, lines[-2:]))
    # 8 a big inventory
    srv("stop")
    sql("INSERT INTO inventory (char_id,nameid,amount,identify) VALUES " + ",".join("(%d,2301,1,1)" % cid for _ in range(120)))
    srv("start"); time.sleep(7)
    lines, menus, nid = talk([1, 255])
    m = menus[1] if len(menus) > 1 else []
    check("8 120 more shirts: the enchant menu still opens with all of them", len(m) >= 122, (len(m), lines[-3:]))
finally:
    srv("stop"); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
