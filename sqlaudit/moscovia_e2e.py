#!/usr/bin/env python3
"""moscovia_e2e.py <run dir>: Moscovia fields and dungeons ported from eAthena (S. 2026-11-29: no monsters, no
warps past the town).
 0 the map-server loads the new spawn and warp files without errors
 1 every spawn line of npc/mobs_uaro/{fields/moscovia,dungeons/mosk_dun}.txt has its monsters on the map (@mobsearch)
 2 walking onto the mosk_fild02 cave entrance (190,257) takes the character to mosk_dun01
 3 a mosk_in room warp (99,126) moves the character inside mosk_in to 21,116
 4 the mapflags: @mapinfo on mosk_dun01 lists Night, not NoMemo (S. removed nomemo outdoors, bdd6cb61)"""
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
U, N, PW = "moskgm01", "MoskGm01", "mkpw01"
def walk(sock, x, y):
    sock.sendall(struct.pack("<H", 0xA7) + bytes(3) + bytes([(x >> 2) & 0xFF, ((x << 6) | ((y >> 4) & 0x3F)) & 0xFF, (y << 4) & 0xFF]))
def mapchange(pk):
    for pid, p in pk:
        if pid == 0x91:
            return p[2:18].split(b"\0")[0].decode("latin-1"), struct.unpack_from("<HH", p, 18)
    return None
def lines(pk): return [p[4:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0x8e]
spawns = []
for f in ("fields/moscovia.txt", "dungeons/mosk_dun.txt"):
    for l in open(os.path.join(run, "npc/mobs_uaro", f)):
        c = l.rstrip("\n").split("\t")
        if len(c) == 4 and "monster" in c[1]:
            spawns.append((c[0].split(",")[0], int(c[3].split(",")[0]), int(c[3].split(",")[1])))
want = {}
for m, mid, n in spawns:
    want[(m, mid)] = want.get((m, mid), 0) + n
try:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 99)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,30,10,0,500,500,50,50,'prontera',150,150,'prontera',150,150)" % (aid, N))
    m0 = len(mapout())
    srv("start"); time.sleep(8)
    out = mapout()[m0:]
    bad = [l for l in out.splitlines() if re.search(r"mosk_dun\.txt|mosk_in\.txt|mobs_uaro/fields/moscovia|mapflag/(night|nomemo|noteleport|nobranch|nopvp)", l)]
    check("0 the new files load without errors", not bad, bad[:4])
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    def go(m, x, y):
        chat(s.map_sock, N, "@warp %s %d %d" % (m, x, y)); pk = list(st.packets(1.5))
        s.map_sock.sendall(struct.pack("<H", 0x7d)); pk += list(st.packets(1.5)); return pk
    short = []
    for (m, mid), n in sorted(want.items()):
        go(m, 100, 100)
        chat(s.map_sock, N, "@mobsearch %d" % mid)
        got = [l for l in lines(st.packets(2)) if not l.startswith("Mob Search") and not l.startswith(N)]
        if len(got) < n: short.append((m, mid, n, len(got)))
    check("1 every Moscovia spawn is on its map (%d spawn groups)" % len(want), not short, short[:5])
    go("mosk_fild02", 190, 252); time.sleep(0.5)
    walk(s.map_sock, 190, 257); pk = list(st.packets(4))
    mc = mapchange(pk)
    s.map_sock.sendall(struct.pack("<H", 0x7d)); list(st.packets(1))  # LoadEndAck on the new map
    check("2 the mosk_fild02 cave entrance leads to mosk_dun01", mc is not None and mc[0].startswith("mosk_dun01"), (mc, [hex(p) for p, _ in pk][:15]))
    go("mosk_in", 99, 122); time.sleep(0.5)
    walk(s.map_sock, 99, 126); pk = list(st.packets(4))
    mc = mapchange(pk)
    s.map_sock.sendall(struct.pack("<H", 0x7d)); list(st.packets(1))
    check("3 the mosk_in room warp 99,126 -> 21,116", mc is not None and mc[0].startswith("mosk_in") and mc[1] == (21, 116), (mc, [hex(p) for p, _ in pk][:12]))
    go("mosk_dun01", 189, 50)
    chat(s.map_sock, N, "@mapinfo 0 mosk_dun01"); ln = lines(st.packets(2))
    flags = " ".join(ln)
    check("4 @mapinfo mosk_dun01: Night on, NoMemo off", "NoMemo" not in flags and "Night" in flags, ln)
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
