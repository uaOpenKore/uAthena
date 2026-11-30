#!/usr/bin/env python3
"""arena_e2e.py <run dir>: the Izlude Arena from eAthena (S. 2026-11-30, "arena can be on") and the waiting-room
fee / level range it needs ([chatreq]: waitingroom "<title>",<limit>,"<event>",<trigger>,<zeny>,<min>,<max>).
 0 the arena files load without script errors
 1 a level 5 character cannot join the Acolyte Waiting Room (levels 10-99): 0xda fail 5
 2 a level 50 one with 5,000 zeny joins it, is warped to force_5-1 and pays 1,000 (DB zeny 4,000 after the save)"""
import os, struct, subprocess, sys, time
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
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths()
def mk(u, n, lv, zeny):
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u); sql("DELETE FROM login WHERE userid='%s'" % u)
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', 'arpw01', 'M', 'a@a.com')" % u)
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % u))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',4,%d,10,%d,500,500,50,50,'arena_room',136,134,'prontera',150,150)" % (aid, n, lv, zeny))
def chat_id(st, pk):
    for pid, p in pk:
        if pid == 0xd7 and b"Acolyte" in p: return struct.unpack_from("<I", p, 8)[0]
try:
    srv("stop")
    mk("arlo01", "ArLo01", 5, 5000); mk("arhi01", "ArHi01", 50, 5000)
    m0 = len(mapout()); srv("start"); time.sleep(8)
    out = mapout()[m0:]
    bad = [l for l in out.splitlines() if "/arena/" in l and ("script error" in l or "Error" in l)]
    check("0 the arena files load without script errors", not bad, bad[:3])
    s = enter_map("arlo01", "arpw01", "ArLo01", log=lambda *a: None); st = Stream(s.map_sock, L); pk = list(st.packets(2))
    cid = chat_id(st, pk)
    s.map_sock.sendall(struct.pack("<HI8s", 0xd9, cid or 0, b"")); pk = list(st.packets(2))
    fail = [p[2] for pid, p in pk if pid == 0xda]
    check("1 level 5: refused by the Acolyte Waiting Room (fail 5)", cid is not None and fail == [5], (cid, fail))
    s.quit_game(wait=1)
    s = enter_map("arhi01", "arpw01", "ArHi01", log=lambda *a: None); list(Stream(s.map_sock, L).packets(2)); s.quit_game(wait=2)
    srv("stop"); sql("UPDATE `char` SET zeny=5000, last_map='arena_room', last_x=136, last_y=134 WHERE name='ArHi01'")  # the first-login zeny jump is past
    srv("start"); time.sleep(8)
    s = enter_map("arhi01", "arpw01", "ArHi01", log=lambda *a: None); st = Stream(s.map_sock, L); pk = list(st.packets(2))
    cid = chat_id(st, pk)
    s.map_sock.sendall(struct.pack("<HI8s", 0xd9, cid or 0, b"")); pk = list(st.packets(3))
    mc = [p[2:18].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0x91]
    check("2a level 50: joins and lands on force_5-1", bool(mc) and mc[0].startswith("force_5-1"), (cid, mc, [hex(a) for a, b in pk][:12]))
    s.map_sock.sendall(struct.pack("<H", 0x7d)); list(st.packets(1))
    s.quit_game(wait=2); time.sleep(1); srv("stop")
    z = sql("SELECT zeny FROM `char` WHERE name='ArHi01'")
    check("2b the 1,000 zeny fee is paid (DB 4000)", z == "4000", z)
finally:
    srv("stop")
    for u in ("arlo01", "arhi01"):
        sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u); sql("DELETE FROM login WHERE userid='%s'" % u)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
