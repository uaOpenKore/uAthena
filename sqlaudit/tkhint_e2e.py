#!/usr/bin/env python3
"""tkhint_e2e.py <run dir>: the Taekwon Mission says where its target lives (uaRO-HD 3.0.22, S. 2026-11-30).
A Taekwon casts Taekwon Mission (493) twice:
 1 the first cast gives a mission and the line 'Taekwon Mission: <name> -- found on <map> (<n>)...'
 2 the maps are real spawn maps of that monster, most first, at most 4 (+ 'and N more maps')
 3 the second cast (mission kept) repeats the line for the current target"""
import os, re, struct, subprocess, sys, time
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
L = load_lengths()
U, N = "tkh01", "TkHint01"
def skill_pkt(skill, lv, target):  # 0x72 useskilltoid (v22): lv at 6, skill at 10, target at 21
    return struct.pack("<H", 0x72) + b"\0" * 4 + struct.pack("<H", lv) + b"\0" * 2 + struct.pack("<H", skill) + b"\0" * 9 + struct.pack("<I", target)
try:
    sql("DELETE s FROM skill s JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', 'tkpw01', 'M', 'a@a.com', 0)" % U)
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',4046,50,40,3000,3000,300,300,'prontera',150,150,'prontera',150,150)" % (aid, N))
    cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % N))
    sql("INSERT INTO skill (char_id, id, lv) VALUES (%d, 1, 9), (%d, 424, 5), (%d, 493, 1)" % (cid, cid, cid))  # Basic 9 (else the Novice tree), 493 needs 424 lv 5
    srv("start"); time.sleep(3)
    s = enter_map(U, "tkpw01", N, log=lambda *a: None); st = Stream(s.map_sock, L)
    s.map_sock.sendall(struct.pack("<H", 0x7d))
    list(st.packets(3))
    mission = [0]
    def cast():
        s.map_sock.sendall(skill_pkt(493, 1, s.aid))
        pk = list(st.packets(3))
        for pid, p in pk:
            if pid == 0x20e: mission[0] = struct.unpack_from("<I", p, 26)[0]  # the mission info: name, mob id
        return [p[4:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0x8e]
    l1 = [m for m in cast() if m.startswith("Taekwon Mission: ")]
    check("1 the first cast says where the target lives", len(l1) == 1 and " -- found on " in l1[0], l1)
    m = re.match(r"Taekwon Mission: (.+?) -- found on (.+?)(?: and (\d+) more maps)?$", l1[0]) if l1 else None
    maps = re.findall(r"(\w+) \((\d+)\)", m.group(2)) if m else []
    tid = mission[0]
    lines = subprocess.run(["grep", "-rhP", r"^[^/\t][^\t]*\t(boss_)?monster\t[^\t]*\t%d," % tid, os.path.join(run, "npc/")],
                           stdout=subprocess.PIPE, text=True, errors="replace").stdout.splitlines()
    real = {}
    for ln in lines:
        f = ln.split("\t"); mp = f[0].split(",")[0]
        try: real[mp] = real.get(mp, 0) + int(f[3].split(",")[1])
        except (IndexError, ValueError): pass
    counts = [int(c) for _, c in maps]
    check("2 at most 4 maps, most first, each a spawn map of mob %d with its count" % tid,
          0 < len(maps) <= 4 and counts == sorted(counts, reverse=True) and all(real.get(mp) == int(c) for mp, c in maps),
          (maps, sorted(real.items(), key=lambda x: -x[1])[:6]))
    l2 = [m for m in cast() if m.startswith("Taekwon Mission: ")]
    check("3 the second cast repeats it for the kept target", l2 == l1, (l1, l2))
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop")
    sql("DELETE s FROM skill s JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
