#!/usr/bin/env python3
"""npcport_e2e.py <run dir>: NPCs ported from eAthena 29.11 stand where they should (S. 2026-11-29: Veins lacked its
town NPCs and guides; the Veins/Brasilis inns, the Veins Cool Event staff and the Moscovia weapon/armor dealers were
missing too). A GM warps next to each and asks the names around.
 0 the new files load without errors
 1 each NPC below is seen
 2 the ve_fild06 81,177 script warp takes the character to ve_fild04 or ve_fild05"""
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
U, N, PW = "npcpgm01", "NpcpGm01", "nppw01"
NPCS = [("veins", 210, 345, "Veins Guide"), ("veins", 189, 101, "Veins Guide"), ("veins", 162, 34, "Towner"),
        ("veins", 208, 128, "Cool Event Corp. Staff"), ("ve_in", 157, 219, "Inn Master"), ("ve_in", 119, 386, "Prisoner"),
        ("bra_in01", 27, 24, "Hotel Keeper"), ("mosk_in", 31, 180, "Weapon Dealer"), ("mosk_in", 79, 178, "Armor Dealer")]
FILES = ("backport/cities/veins.txt", "backport/guides/guides_veins.txt", "backport/merchants/inns_shops_backport.txt",
         "warps/backport/fields/veins_fild.txt", "kafras/cool_event_corp.txt")
import zlib
def cells(mname):
    b = open(os.path.join(run, "db/mapinfo.txt"), "rb").read()
    hs, ms, n, fs = struct.unpack_from("<4i", b, 0)
    for i in range(n):
        fn, xs, ys, wh, pos, comp, clen = struct.unpack_from("<32s6i", b, hs + i * ms)
        if fn.split(b"\0")[0].decode().replace(".gat", "") == mname:
            g = zlib.decompress(b[pos:pos + clen]) if comp else b[pos:pos + xs * ys]
            return lambda x, y: 0 <= x < xs and 0 <= y < ys and g[x + y * xs] not in (1, 5)
    return lambda x, y: True
def near(m, x, y):
    ok_ = cells(m)
    for r in range(0, 6):
        for dx in range(-r, r + 1):
            for dy in range(-r, r + 1):
                if max(abs(dx), abs(dy)) == r and ok_(x + dx, y + dy): return x + dx, y + dy
    return x, y
def walk(sock, x, y):
    sock.sendall(struct.pack("<H", 0xA7) + bytes(3) + bytes([(x >> 2) & 0xFF, ((x << 6) | ((y >> 4) & 0x3F)) & 0xFF, (y << 4) & 0xFF]))
try:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 99)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,30,10,500,500,50,50,'prontera',150,150,'prontera',150,150)" % (aid, N))
    m0 = len(mapout()); srv("start"); time.sleep(8)
    out = mapout()[m0:]
    bad = [l for l in out.splitlines() if any(f in l for f in FILES) and ("Error" in l or "Warning" in l)]
    check("0 the new files load without errors", not bad, bad[:4])
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    def go(m, x, y):
        chat(s.map_sock, N, "@warp %s %d %d" % (m, x, y)); pk = list(st.packets(1.2))
        s.map_sock.sendall(struct.pack("<H", 0x7d)); pk += list(st.packets(1.2)); return pk
    missing = []
    for m, x, y, name in NPCS:
        pk = go(m, *near(m, x, y))
        ids = set(struct.unpack_from("<I", p, 2)[0] for pid, p in pk if pid in (0x78, 0x7c, 0x22a, 0x22b))
        for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
        names = [p[6:30].split(b"\0")[0].decode("latin-1") for pid, p in st.packets(1.5) if pid == 0x95]
        if not any(n.startswith(name) for n in names): missing.append((m, x, y, name, names[:6]))
    check("1 %d ported NPCs stand where they should" % len(NPCS), not missing, missing[:4])
    go("ve_fild06", 81, 181); time.sleep(0.5)
    walk(s.map_sock, 81, 177); pk = list(st.packets(4))
    mc = [p[2:18].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0x91]
    check("2 the ve_fild06 81,177 warp leads to ve_fild04/05", bool(mc) and mc[0].split(".")[0] in ("ve_fild04", "ve_fild05"), mc)
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
