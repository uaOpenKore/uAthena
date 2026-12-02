#!/usr/bin/env python3
"""enchanarm_e2e.py <run dir>: the pre-renewal Apprentice Craftsman (npc/merchants/enchan_arm.txt, S. 2026-12-02).
 1 soft uaRO rules: each try costs 400,000 zeny; the armor keeps refine +7 and its Poring Card and either gets a
   STR/INT/DEX/AGI/VIT/LUK +1..+3 stone (4700-4752) in card slot 4 or stays as it was (failed enchant)
 2 the stone's bonus counts: a worn enchanted Mantle shows the stat bonus in 0x141
 3 a rented armor is refused: zeny and the item stay as they were"""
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
U, N, PW = "encharm1", "EnchArm01", "eapw01"
MANTLE = 2307
STONES = {4700 + 10 * s + p for s in range(6) for p in range(3)}
SPAWN = (0x78, 0x7c, 0x22a, 0x22b, 0x7f9, 0x857, 0x858, 0x915, 0x9dd, 0x9fe, 0x9ff)
def clean():
    sql("DELETE FROM inventory WHERE char_id IN (SELECT c.char_id FROM `char` c JOIN login l ON l.account_id=c.account_id WHERE l.userid='%s')" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)

def dialog(choices):
    """log in at the NPC, click it and answer: 0xb5 next -> 0xb9, 0xb7 menu -> 0xb8 <next choice>, 0xb6 close
    -> 0x146. Returns (dialog lines, {0x141 type: bonus} of the login; 13..18 = STR AGI VIT INT DEX LUK)."""
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, load_lengths())
    s.map_sock.sendall(struct.pack("<H", 0x7d))
    ids, stats = set(), {}
    for pid, p in st.packets(3):
        if pid in SPAWN: ids.add(struct.unpack_from("<I", p, 2 if pid in (0x78, 0x7c, 0x22a, 0x22b) else 4)[0])
        if pid == 0x141: stats[struct.unpack_from("<I", p, 2)[0]] = struct.unpack_from("<i", p, 10)[0]
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    nid = 0
    for pid, p in st.packets(2):
        if pid == 0x95 and p[6:30].split(b"\0")[0] == b"Apprentice Craftsman": nid = struct.unpack_from("<I", p, 2)[0]
    lines, q = [], list(choices)
    if nid:
        s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
        for _ in range(40):
            got = list(st.packets(1.5))
            if not got: break
            done = False
            for pid, p in got:
                if pid == 0xb4: lines.append(p[8:].split(b"\0")[0].decode("latin-1"))
                elif pid == 0xb5: s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
                elif pid == 0xb7: s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, q.pop(0) if q else 255))
                elif pid == 0xb6: s.map_sock.sendall(struct.pack("<HI", 0x146, nid)); done = True
            if done: break
        list(st.packets(2))
    try: s.quit_game(wait=2)
    except Exception: pass
    return lines, stats

def put(zeny, expire=0, equip=0):
    sql("DELETE FROM inventory WHERE char_id=%d" % cid)
    sql("UPDATE `char` SET zeny=%d WHERE char_id=%d" % (zeny, cid))
    sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify,refine,card0,expire_time) VALUES (%d,%d,1,%d,1,7,4001,%d)"
        % (cid, MANTLE, equip, expire))
def state():
    z = int(sql("SELECT zeny FROM `char` WHERE char_id=%d" % cid))
    rows = [tuple(int(x) for x in r.split()) for r in sql("SELECT nameid,refine,card0,card1,card2,card3 FROM inventory WHERE char_id=%d" % cid).split("\n") if r.strip()]
    return z, rows
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 0)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,30,10,500,500,50,50,'prontera',165,62,'prontera',165,62)" % (aid, N))
    cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % N))
    # first login once: login rewards (zeny etc.) must not count as part of a try
    srv("start"); time.sleep(3); dialog([]); srv("stop")
    # 1 several tries: menu 1 Non Slotted Armor, item 1 = Mantle, 2 = Go ahead
    good = bad = 0; enchanted = None
    for t in range(8):
        put(1000000)
        srv("start"); time.sleep(3); lines, _ = dialog([1, 1, 2]); srv("stop")
        z, rows = state()
        if z == 600000 and len(rows) == 1 and rows[0][:5] == (MANTLE, 7, 4001, 0, 0) and rows[0][5] in STONES:
            good += 1; enchanted = rows[0][5]
        elif z == 600000 and len(rows) == 1 and rows[0] == (MANTLE, 7, 4001, 0, 0, 0):
            bad += 1
        else:
            check("try %d ends as enchant or destroyed armor" % t, False, (z, rows, lines[-3:]))
    check("8 tries: each one enchanted (refine/card kept, stone in slot 4) or left as it was, 400k each", good + bad == 8, (good, bad))
    check("at least one enchant succeeded (36/50 per try)", good > 0, (good, bad))
    # 2 the stone gives its stat while worn
    if enchanted:
        stat = (enchanted - 4700) // 10; plus = (enchanted - 4700) % 10 + 1
        sp = [13, 16, 17, 14, 15, 18][stat]   # stone order STR INT DEX AGI VIT LUK -> SP_STR.. of 0x141
        sql("DELETE FROM inventory WHERE char_id=%d" % cid)
        sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify) VALUES (%d,%d,1,16,1)" % (cid, MANTLE))
        srv("start"); time.sleep(3); _, base = dialog([]); srv("stop")
        sql("UPDATE inventory SET card3=%d WHERE char_id=%d" % (enchanted, cid))
        srv("start"); time.sleep(3); _, withs = dialog([]); srv("stop")
        check("worn enchanted Mantle (armor): stat bonus +%d (SP %d)" % (plus, sp),
              withs.get(sp, 0) - base.get(sp, 0) == plus, (base, withs))
    # 3 rented armor is refused
    put(1000000, expire=int(time.time()) + 86400)
    srv("start"); time.sleep(3); lines, _ = dialog([1, 1, 2]); srv("stop")
    z, rows = state()
    check("rented armor: refused, zeny and the item untouched", z == 1000000 and rows and rows[0][:3] == (MANTLE, 7, 4001),
          (z, rows, lines[-2:]))
finally:
    srv("stop"); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
