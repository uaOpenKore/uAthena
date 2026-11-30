#!/usr/bin/env python3
"""bossnia_e2e.py <run dir>: the Bossnia event (S. 2026-11-30, "switch Bossnia on").
 0 the Bossnia files load without errors
 1 every spawn group of npc/mobs_uaro/dungeons/bossnia.txt is on its map (@mobsearch)
 2 Bossnia Staff#1 in prontera: a player with 10,000 zeny picks 'First', pays 5,000 and lands on bossnia_01
The exits (bossnia_0N 204,204 -> prontera): warpport_e2e.py <run> backport/events/bossnia.txt (a player shown
among the MVPs here is killed before it can walk out)."""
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
def walk(sock, x, y):
    sock.sendall(struct.pack("<H", 0xA7) + bytes(3) + bytes([(x >> 2) & 0xFF, ((x << 6) | ((y >> 4) & 0x3F)) & 0xFF, (y << 4) & 0xFF]))
def mk(u, n, lvl, zeny, m, x, y):
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u); sql("DELETE FROM login WHERE userid='%s'" % u)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', 'bnpw01', 'M', 'a@a.com', %d)" % (u, lvl))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % u))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,50,10,%d,500,500,50,50,'%s',%d,%d,'prontera',150,150)" % (aid, n, zeny, m, x, y))
want = {}
for l in open(os.path.join(run, "npc/mobs_uaro/dungeons/bossnia.txt")):
    c = l.rstrip("\n").split("\t")
    if len(c) == 4 and c[1] == "monster":
        a = c[3].split(","); k = (c[0].split(",")[0], int(a[0])); want[k] = want.get(k, 0) + int(a[1])
try:
    srv("stop")
    mk("bngm01", "BnGm01", 99, 0, "prontera", 150, 150)
    mk("bnpl01", "BnPl01", 99, 10000, "prontera", 132, 122)  # GM only to @hide from the MVPs inside
    m0 = len(mapout()); srv("start"); time.sleep(8)
    out = mapout()[m0:]
    bad = [l for l in out.splitlines() if "bossnia" in l and ("Error" in l or "Warning" in l or "Removing map" in l)
           and ".rsw not found" not in l and "water level" not in l]  # no .rsw for these maps: no water, as their cells say
    check("0 the Bossnia files and maps load without errors", not bad, bad[:4])
    s = enter_map("bngm01", "bnpw01", "BnGm01", log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    chat(s.map_sock, "BnGm01", "@hide"); list(st.packets(1))
    short = []
    for (m, mid), n in sorted(want.items()):
        chat(s.map_sock, "BnGm01", "@warp %s 100 100" % m); list(st.packets(1))
        s.map_sock.sendall(struct.pack("<H", 0x7d)); list(st.packets(0.6))
        chat(s.map_sock, "BnGm01", "@mobsearch %d" % mid)
        got = [p for pid, p in st.packets(2.5) if pid == 0x8e and not p[4:].startswith(b"Mob Search") and not p[4:].startswith(b"BnGm01")]
        if len(got) < n: short.append((m, mid, n, len(got)))
    check("1 every Bossnia spawn group is on its map (%d)" % len(want), not short, short[:5])
    s.quit_game(wait=1)
    p = enter_map("bnpl01", "bnpw01", "BnPl01", log=lambda *a: None); st = Stream(p.map_sock, L); pk = list(st.packets(2))
    time.sleep(4); pk += list(st.packets(2))  # the login zeny updates settle first
    z0 = next((struct.unpack_from("<i", q, 4)[0] for pid, q in reversed(pk) if pid == 0xb1 and struct.unpack_from("<H", q, 2)[0] == 20), 10000)
    chat(p.map_sock, "BnPl01", "@hide"); list(st.packets(1))
    ids = set(struct.unpack_from("<I", q, 2)[0] for pid, q in pk if pid in (0x78, 0x7c))
    for i in ids: p.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    names = {struct.unpack_from("<I", q, 2)[0]: q[6:30].split(b"\0")[0].decode("latin-1") for pid, q in st.packets(1.5) if pid == 0x95}
    npc = next((i for i, n in names.items() if n.startswith("Bossnia Staff")), None)
    p.map_sock.sendall(struct.pack("<HIB", 0x90, npc or 0, 1)); pk = list(st.packets(1))
    zeny, mc, zs = None, None, []
    for step in range(30):
        ids_ = [pid for pid, q in pk]
        for pid, q in pk:
            if pid == 0xb1 and struct.unpack_from("<H", q, 2)[0] == 20: zeny = struct.unpack_from("<i", q, 4)[0]; zs.append(zeny)
            if pid == 0x91: mc = (q[2:18].split(b"\0")[0].decode("latin-1"),) + struct.unpack_from("<HH", q, 18)
        if mc: break
        if 0xb7 in ids_: p.map_sock.sendall(struct.pack("<HIB", 0xb8, npc, 1))
        elif 0xb5 in ids_: p.map_sock.sendall(struct.pack("<HI", 0xb9, npc))
        elif 0xb6 in ids_: p.map_sock.sendall(struct.pack("<HI", 0x146, npc))
        else: break
        pk = list(st.packets(0.6))
    check("2 Bossnia Staff: 5,000 zeny taken, the player lands on bossnia_01", npc is not None and any(b - a == -5000 for a, b in zip([z0] + zs, zs)) and mc and mc[0].startswith("bossnia_01"), (npc, z0, zs, mc))
    try: p.quit_game(wait=1)
    except Exception: pass
finally:
    srv("stop")
    for u in ("bngm01", "bnpl01"):
        sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u); sql("DELETE FROM login WHERE userid='%s'" % u)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
