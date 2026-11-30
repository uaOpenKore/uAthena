#!/usr/bin/env python3
"""woese_e2e.py <run dir>: War of Emperium SE ([agit2], eAthena guild2, S. 2026-11-30).
 0 the guild2 files load without script errors, castle_db has 34 entries
 1 @agitstart2 runs the OnAgitStart2 events of the 10 castles (map.out 'NPC_Event:[OnAgitStart2] Run (N)', N >= 10)
 The GM's guild owns arug_cas01 (castle 29, set in guild_castle while the servers are down): only an owned
 castle gets its defences, and its members stay inside when WoE SE starts.
 2 arug_cas01 during WoE SE: the Emperium (1288), the barricades (1905) and the guardian stones (1907/1908) are up
 3 the barricade wall of arug_cas01 (setwall 238,74 x8) blocks the gate: walking from 241,77 to 241,71 works before,
   is refused during WoE SE, and works again after @agitend2 (delwall)"""
import os, re, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths, enter_map, chat  # noqa: E402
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
U, N = "wsgm01", "WsGm01"
def walk(sock, x, y):
    sock.sendall(struct.pack("<H", 0xA7) + bytes(3) + bytes([(x >> 2) & 0xFF, ((x << 6) | ((y >> 4) & 0x3F)) & 0xFF, (y << 4) & 0xFF]))
def lines(pk): return [p[4:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0x8e]
try:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', 'wspw01', 'M', 'a@a.com', 99)" % U)
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,99,50,9000,9000,500,500,'arug_cas01',241,77,'prontera',150,150)" % (aid, N))  # in the castle: nowarpto keeps @warp out
    m0 = len(mapout()); srv("start"); time.sleep(10)
    out = mapout()[m0:]
    bad = [l for l in out.splitlines() if "guild2" in l and ("script error" in l or "Error" in l)]
    check("0 guild2 loads, castle_db 34", not bad and "Done reading '34' entries in 'castle_db.txt'" in out, bad[:3])
    s = enter_map(U, "wspw01", N, log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    chat(s.map_sock, N, "@guild WsGuild%d" % (int(time.time()) % 100000)); list(st.packets(3))
    gid = sql("SELECT IFNULL(MAX(guild_id),0) FROM guild WHERE master='%s'" % N)
    s.quit_game(wait=2); srv("stop")
    sql("REPLACE INTO guild_castle (castle_id, guild_id) VALUES (29, %s)" % gid)
    sql("UPDATE `char` SET last_map='arug_cas01', last_x=241, last_y=77 WHERE name='%s'" % N)
    srv("start"); time.sleep(10)
    s = enter_map(U, "wspw01", N, log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    def go(m, x, y):
        chat(s.map_sock, N, "@warp %s %d %d" % (m, x, y)); list(st.packets(1))
        s.map_sock.sendall(struct.pack("<H", 0x7d)); list(st.packets(1))
    def try_walk(x0, y0, x, y):
        global s, st
        walk(s.map_sock, x, y); okw = any(pid == 0x87 for pid, p in st.packets(3))
        walk(s.map_sock, x0, y0); list(st.packets(3))  # back to the start
        return okw
    before = try_walk(241, 77, 241, 71)
    m1 = len(mapout())
    chat(s.map_sock, N, "@agitstart2"); list(st.packets(3)); time.sleep(2)
    o = mapout()[m1:]
    mm = re.search(r"NPC_Event:\[OnAgitStart2\] Run \((\d+)\) Events", o)
    check("1 @agitstart2: OnAgitStart2 events run (>= 10)", mm and int(mm.group(1)) >= 10, mm.group(0) if mm else o[-300:])
    # the start sent everyone outside the owner guild out of the castle (MapRespawnGuildID): back in by a relog
    s.quit_game(wait=2); time.sleep(1)
    sql("UPDATE `char` SET last_map='arug_cas01', last_x=241, last_y=77 WHERE name='%s'" % N)
    s = enter_map(U, "wspw01", N, log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    cnt = {}
    for mid in (1288, 1905, 1907, 1908):
        chat(s.map_sock, N, "@mobsearch %d" % mid)
        cnt[mid] = len([l for l in lines(st.packets(1.5)) if not l.startswith("Mob Search") and not l.startswith(N)])
    check("2 arug_cas01: Emperium, barricades, guardian stones are up", cnt[1288] >= 1 and cnt[1905] >= 4 and cnt[1907] + cnt[1908] >= 2, cnt)
    during = try_walk(241, 77, 241, 71)
    chat(s.map_sock, N, "@agitend2"); list(st.packets(3)); time.sleep(1)
    s.quit_game(wait=2); time.sleep(1)
    sql("UPDATE `char` SET last_map='arug_cas01', last_x=241, last_y=77 WHERE name='%s'" % N)
    s = enter_map(U, "wspw01", N, log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    after = try_walk(241, 77, 241, 71)
    check("3 the arug_cas01 gate wall: walk ok before, refused during WoE SE, ok after", before and not during and after, (before, during, after))
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop")
    gid = sql("SELECT IFNULL(MAX(guild_id),0) FROM guild WHERE master='%s'" % N)
    sql("DELETE FROM guild_castle WHERE castle_id=29")
    if gid not in ("", "0"):
        for t in ("guild", "guild_member", "guild_position", "guild_storage", "guild_skill", "guild_alliance", "guild_expulsion"):
            sql("DELETE FROM `%s` WHERE guild_id=%s" % (t, gid))
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
