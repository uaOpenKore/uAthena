#!/usr/bin/env python3
"""storagefee_e2e.py <run dir>: @storage costs what the Kafra takes (40), @gstorage twice that (80), with a system
line in the chat (S. 2026-11-29; storage_cmd_price / gstorage_cmd_price / storage_cmd_free_gm_level).
 0 a GM (level 99) makes a guild; @storage is free for it (no zeny taken, no 'paid' line)
 1 a player with 150 zeny: @storage opens, 'Storage: 40 zeny paid.', zeny 110
 2 @gstorage opens, 'Guild storage: 80 zeny paid.', zeny 30
 3 with 30 zeny: @storage -> 'Not enough zeny: @storage costs 40 zeny.', nothing opens, zeny stays 30
 4 @gstorage -> 'Not enough zeny: @gstorage costs 80 zeny.', nothing opens"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths, enter_map, chat  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
L = load_lengths()
U, N, PW = "stfee01", "StFee01", "sfpw01"

def zeny_of(pk, z):
    for pid, p in pk:
        if pid == 0xb1 and struct.unpack_from("<H", p, 2)[0] == 20: z = struct.unpack_from("<i", p, 4)[0]
    return z

def cmd(s, st, text, z):
    chat(s.map_sock, N, text); pk = list(st.packets(2))
    lines = [p[4:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0x8e]
    opened = any(pid == 0xf2 for pid, p in pk)  # the storage amount line comes with every opened storage
    if opened:
        s.map_sock.sendall(struct.pack("<H", 0x193))  # v22 closekafra; list(st.packets(1))
    return zeny_of(pk, z), lines, opened

def enter():
    for k in range(15):
        try:
            s = enter_map(U, PW, N, log=lambda *a: None); break
        except Exception:
            if k == 14: raise
            time.sleep(1)
    st = Stream(s.map_sock, L); pk = list(st.packets(2))
    return s, st, zeny_of(pk, None)

try:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 99)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,30,10,150,100,100,10,10,'prontera',150,150,'prontera',150,150)" % (aid, N))
    srv("start"); time.sleep(6)

    s, st, z0 = enter()
    z0 = 150 if z0 is None else z0
    chat(s.map_sock, N, "@guild StFeeGuild%d" % (int(time.time()) % 100000)); list(st.packets(3))
    z, lines, opened = cmd(s, st, "@storage", z0)
    gid = sql("SELECT IFNULL(MAX(guild_id),0) FROM guild WHERE master='%s'" % N)
    check("0 a GM makes a guild, @storage is free for it", gid not in ("", "0") and opened and z in (None, z0)
          and not any("paid" in l for l in lines), (gid, opened, z0, z, lines))
    try: s.quit_game(wait=2)
    except Exception: pass
    srv("stop")  # the map-server reads the GM levels at start
    sql("UPDATE login SET level=0 WHERE userid='%s'" % U)
    sql("UPDATE `char` SET zeny=150 WHERE name='%s'" % N)
    srv("start"); time.sleep(6)

    s, st, z = enter()
    z0 = z = 150 if z is None else z  # the zeny line does not always come with the map entry
    z, lines, opened = cmd(s, st, "@storage", z)
    check("1 %s zeny: @storage opens, 'Storage: 40 zeny paid.'" % z0, opened and z == z0 - 40 and "Storage: 40 zeny paid." in lines,
          (opened, z0, z, lines))
    z1 = z
    z, lines, opened = cmd(s, st, "@gstorage", z)
    check("2 @gstorage opens, 'Guild storage: 80 zeny paid.'", opened and z == z1 - 80 and "Guild storage: 80 zeny paid." in lines,
          (opened, z1, z, lines))
    z3 = z
    z, lines, opened = cmd(s, st, "@storage", z)
    check("3 %s zeny: @storage -> not enough, nothing opens" % z3, not opened and z == z3
          and "Not enough zeny: @storage costs 40 zeny." in lines and not any("failed" in l for l in lines), (opened, z3, z, lines))
    z, lines, opened = cmd(s, st, "@gstorage", z)
    check("4 @gstorage -> not enough, nothing opens", not opened and z == z3
          and "Not enough zeny: @gstorage costs 80 zeny." in lines, (opened, z, lines))
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop")
    gid = sql("SELECT IFNULL(MAX(guild_id),0) FROM guild WHERE master='%s'" % N)
    if gid not in ("", "0"):
        for t in ("guild", "guild_member", "guild_position", "guild_storage", "guild_skill", "guild_alliance", "guild_expulsion"):
            sql("DELETE FROM `%s` WHERE guild_id=%s" % (t, gid))
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
