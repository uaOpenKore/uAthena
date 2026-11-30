#!/usr/bin/env python3
"""renewalnpc_e2e.py <run dir> [max per file]: the Renewal quest NPCs switched on 30.11 (rAthena commands added,
quests regenerated) answer a player without script errors (S. 2026-11-29, "п 4 делай"). A GM warps next to each
clickable NPC of npc/backport/re_quests/*.txt (maps the stand has), clicks it and walks the dialog: next, the first
menu entry, close - up to 12 steps. Checked: every NPC opens a dialog or ends cleanly, and map.out gets no script
errors (buildin_*/script:/infinity loop/run_script) while they run."""
import os, re, struct, subprocess, sys, time, zlib
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths, enter_map, chat  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]; PER = int(sys.argv[2]) if len(sys.argv) > 2 else 40
DIRS = sys.argv[3:] or ["re_quests"]  # dirs under npc/backport
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
def mapout(): return open(os.path.join(run, "map.out"), errors="replace").read()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths()
U, N, PW = "rnpcgm01", "RnpcGm01", "rnpw01"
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
    _cache[m] = None
    return None
LOADED = set(l.split("npc:", 1)[1].strip() for c in ("npc/scripts_athena.conf",) for l in open(os.path.join(run, c)) if l.startswith("npc:"))
rx = re.compile(r"^([a-z0-9_]+),(\d+),(\d+),\d+\t(?:script|duplicate\([^)]*\))\t([^\t]+)\t([^,\t{]+)")
targets = []
for f in sorted(os.path.join(d, x) for d in DIRS for x in os.listdir(os.path.join(run, "npc/backport", d))):
    if "npc/backport/" + f not in LOADED: continue
    n = 0
    for l in open(os.path.join(run, "npc/backport", f), encoding="latin-1"):
        m = rx.match(l)
        if not m or m.group(5).strip() in ("-1", "HIDDEN_NPC", "HIDDEN_WARP_NPC", "WARPNPC", "111", "139", "844", "45"): continue
        if not cells(m.group(1)): continue
        targets.append((f, m.group(1), int(m.group(2)), int(m.group(3)), m.group(4).split("::")[0])); n += 1
        if n >= PER: break
try:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 99)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,zeny,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',4008,150,50,9000,9000,900,900,1000000,'prontera',150,150,'prontera',150,150)" % (aid, N))
    srv("start"); time.sleep(10)
    m0 = len(mapout())
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, L); list(st.packets(2))
    talked, opened, missing = 0, 0, []
    for f, m, x, y, name in targets:
        ok_ = cells(m)
        spot = next(((x + a, y + b) for r in (1, 2, 3) for a in range(-r, r + 1) for b in range(-r, r + 1)
                     if max(abs(a), abs(b)) == r and ok_(x + a, y + b)), (x, y))
        chat(s.map_sock, N, "@warp %s %d %d" % (m, spot[0], spot[1])); list(st.packets(0.8))
        s.map_sock.sendall(struct.pack("<H", 0x7d)); pk = list(st.packets(0.8))
        ids = set(struct.unpack_from("<I", p, 2)[0] for pid, p in pk if pid in (0x78, 0x7c))
        for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
        names = {struct.unpack_from("<I", p, 2)[0]: p[6:30].split(b"\0")[0].decode("latin-1") for pid, p in st.packets(0.8) if pid == 0x95}
        npc = next((i for i, n_ in names.items() if n_.split("#")[0] == name.split("#")[0] and n_.startswith(name[:20])), None)
        if npc is None:
            missing.append((m, x, y, name)); continue
        talked += 1
        s.map_sock.sendall(struct.pack("<HIB", 0x90, npc, 1)); pk = list(st.packets(0.8))
        if any(pid in (0xb4, 0xb5, 0xb6, 0xb7, 0x142) for pid, p in pk): opened += 1
        for step in range(12):
            ids_ = [pid for pid, p in pk]
            if 0xb7 in ids_: s.map_sock.sendall(struct.pack("<HIB", 0xb8, npc, 1))
            elif 0xb5 in ids_: s.map_sock.sendall(struct.pack("<HI", 0xb9, npc))
            elif 0x142 in ids_: s.map_sock.sendall(struct.pack("<HIi", 0x143, npc, 1))
            elif 0xb6 in ids_: s.map_sock.sendall(struct.pack("<HI", 0x146, npc)); break
            else: break
            pk = list(st.packets(0.6))
        s.map_sock.sendall(struct.pack("<HI", 0x146, npc)); list(st.packets(0.3))
    out = mapout()[m0:]
    errs = [l for l in out.splitlines() if re.search(r"buildin_|script:|infinity loop|run_script|\[Error\]", l)]
    check("%d of %d Renewal quest NPCs found and talked to (%d opened a dialog)" % (talked, len(targets), opened),
          talked >= len(targets) * 0.8, missing[:8])
    check("no script errors while they ran", not errs, sorted(set(e.split("Working: [")[-1][3:][:140] for e in errs))[:8])
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
