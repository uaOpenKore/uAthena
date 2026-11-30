#!/usr/bin/env python3
"""warpport_e2e.py <run dir> <warp file under npc/>...: every plain warp of the files moves a character that walks
onto it to its target (S. 2026-11-29: the bra_in01 room warps from rAthena). A GM is put 2 cells from the warp on a
walkable cell, walks onto it and must get 0x91 with the target map and cell."""
import os, re, struct, subprocess, sys, time, zlib
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths, enter_map, chat  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]; FILES = sys.argv[2:]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths()
U, N, PW = "wpgm01", "WpGm01", "wppw01"
_cache = {}
def cells(m):
    if m in _cache: return _cache[m]
    b = open(os.path.join(run, "db/mapinfo.txt"), "rb").read()
    hs, ms, n, fs = struct.unpack_from("<4i", b, 0)
    for i in range(n):
        fn, xs, ys, wh, pos, comp, clen = struct.unpack_from("<32s6i", b, hs + i * ms)
        if fn.split(b"\0")[0].decode().replace(".gat", "") == m:
            g = zlib.decompress(b[pos:pos + clen]) if comp else b[pos:pos + xs * ys]
            _cache[m] = lambda x, y: 0 <= x < xs and 0 <= y < ys and g[x + y * xs] not in (1, 5)
            return _cache[m]
    gp = "/GRF/data/%s.gat" % m  # not in the cache yet: the .gat itself
    if os.path.exists(gp):
        g = open(gp, "rb").read(); xs, ys = struct.unpack_from("<II", g, 6)
        t = [struct.unpack_from("<I", g, 14 + 20 * i + 16)[0] for i in range(xs * ys)]
        _cache[m] = lambda x, y: 0 <= x < xs and 0 <= y < ys and t[x + y * xs] not in (1, 5)
        return _cache[m]
def walk(sock, x, y):
    sock.sendall(struct.pack("<H", 0xA7) + bytes(3) + bytes([(x >> 2) & 0xFF, ((x << 6) | ((y >> 4) & 0x3F)) & 0xFF, (y << 4) & 0xFF]))
warps = []
for f in FILES:
    for l in open(os.path.join(run, "npc", f) if os.path.exists(os.path.join(run, "npc", f)) else os.path.join(run, "npc/warps", f)):
        c = l.rstrip("\n").split("\t")
        if len(c) >= 4 and c[1] == "warp":
            s = c[0].split(","); d = c[3].split(",")
            warps.append((s[0], int(s[1]), int(s[2]), d[2], int(d[3]), int(d[4])))
try:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 99)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,30,10,500,500,50,50,'prontera',150,150,'prontera',150,150)" % (aid, N))
    srv("start"); time.sleep(8)
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    bad = []
    for m, x, y, dm, dx, dy in warps:
        ok_ = cells(m)
        start = next(((x + a, y + b) for r in (2, 3) for a in range(-r, r + 1) for b in range(-r, r + 1)
                      if max(abs(a), abs(b)) == r and ok_(x + a, y + b)), None)
        if not start: bad.append((m, x, y, "no free cell")); continue
        chat(s.map_sock, N, "@warp %s %d %d" % (m, start[0], start[1])); list(st.packets(1))
        s.map_sock.sendall(struct.pack("<H", 0x7d)); list(st.packets(0.8))
        walk(s.map_sock, x, y); pk = list(st.packets(3))
        mc = [(p[2:18].split(b"\0")[0].decode("latin-1").replace(".gat", ""),) + struct.unpack_from("<HH", p, 18) for pid, p in pk if pid == 0x91]
        s.map_sock.sendall(struct.pack("<H", 0x7d)); list(st.packets(0.5))
        if not mc or mc[0] != (dm, dx, dy): bad.append((m, x, y, dm, dx, dy, mc[:1]))
    check("%d warps lead where they say" % len(warps), not bad, bad[:5])
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
