#!/usr/bin/env python3
"""buffer_e2e.py <run dir>: Blessing Master clones next to the healers, the blessing costs 249 zeny; the healers heal HP and SP for 50 (S. 2026-11-29).
 0 the map-server loads npc/custom/plague/buffer.txt without warnings, a Blessing Master stands in morocc next to
   the character (one of the 15 clones)
 1 the menu, receive -> 249 zeny less, Blessing and Increase AGI icons come
 2 with 248 zeny: not enough money, zeny stays 248
 3 'leave' in the menu costs nothing
 4 the morocc healer: 50 zeny, HP and SP back to full
 5 the Blessing Master's second entry: a Knight gets the Knight Spirit for 299
 6 a Novice: no spirit for the class, nothing taken"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
def mapout(): return open(os.path.join(run, "map.out"), errors="replace").read()
L = load_lengths()
U, N, PW = "bufbm01", "BufBm01", "bmpw01"
SC_ICON_BLESSING, SC_ICON_INCAGI = 10, 12

def zeny_of(pk, z):
    for pid, p in pk:
        if pid == 0xb1 and struct.unpack_from("<H", p, 2)[0] == 20: z = struct.unpack_from("<i", p, 4)[0]
    return z

def talk(s, st, npc, choice, z):
    """click the NPC, 'next', pick the menu entry; returns (zeny, icons switched on, texts)"""
    pk = []
    s.map_sock.sendall(struct.pack("<HIB", 0x90, npc, 1)); pk += list(st.packets(1))
    s.map_sock.sendall(struct.pack("<HI", 0xb9, npc)); pk += list(st.packets(1))
    s.map_sock.sendall(struct.pack("<HIB", 0xb8, npc, choice)); pk += list(st.packets(7))
    s.map_sock.sendall(struct.pack("<HI", 0x146, npc)); pk += list(st.packets(1))
    icons = set(struct.unpack_from("<H", p, 2)[0] for pid, p in pk if pid == 0x196 and p[8] == 1)
    texts = [p[8:].split(b"\0")[0].decode("cp1251", "replace") for pid, p in pk if pid == 0xb4]
    talk.pk = pk
    return zeny_of(pk, z), icons, texts

try:
    srv("stop")
    for q in ("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U,
              "DELETE FROM login WHERE userid='%s'" % U,
              "INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW)):
        sql(q)
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',7,50,30,600,10,100,1,10,'morocc',170,95,'morocc',170,95)" % (aid, N))
    def enter():
        s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
        assert s.map_enter()[0] == "ok"
        st = Stream(s.map_sock, L); pk = list(st.packets(3))
        z = zeny_of(pk, None)
        ids = set(struct.unpack_from("<I", p, 2)[0] for pid, p in pk if pid in (0x78, 0x7c, 0x22a, 0x22b))
        names = {}
        for i in ids:
            s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
        for pid, p in st.packets(2):
            if pid == 0x95: names[struct.unpack_from("<I", p, 2)[0]] = p[6:30].split(b"\0")[0].decode("latin-1")
        enter.healer = [i for i, n in names.items() if n.startswith("Healer")]
        return s, st, z, [i for i, n in names.items() if n.startswith("Blessing Master")], names
    srv("start"); time.sleep(6)
    warn = [l for l in mapout().splitlines() if "buffer.txt" in l]
    s, st, z0, bm, names = enter()
    check("0 buffer.txt loads without warnings, a Blessing Master stands in morocc", not warn and bool(bm), (warn[:3], list(names.values())[:10]))
    z, icons, texts = talk(s, st, bm[0], 1, z0)
    check("1 %s zeny: the blessing is bought for 249, Blessing and Increase AGI on" % z0, z == z0 - 249 and {SC_ICON_BLESSING, SC_ICON_INCAGI} <= icons,
          (z, icons, texts[-3:]))
    z, icons, texts = talk(s, st, bm[0], 3, z)
    check("3 'leave' costs nothing", z == z0 - 249 and not icons, (z, icons))
    # the healer: 50 zeny, HP and SP full (the character came in with HP 10, SP 1)
    z1 = z
    z, icons, texts = talk(s, st, enter.healer[0] if enter.healer else 0, 1, z)
    par = {}
    for pid, p in talk.pk:
        if pid == 0xb0: par[struct.unpack_from("<H", p, 2)[0]] = struct.unpack_from("<i", p, 4)[0]
    check("4 the healer: 50 zeny, HP and SP restored", bool(enter.healer) and z == z1 - 50 and 5 in par and 7 in par and par[5] > 10 and par[7] > 1,
          (enter.healer, z1, z, par, texts[-2:]))
    # the spirit of the class: a Knight gets the Knight Spirit for 299
    z1 = z
    z, icons, texts = talk(s, st, bm[0], 2, z)
    check("5 the spirit of the class: a Knight pays 299 and gets it (SI_SPIRIT)", z == z1 - 299 and 149 in icons,
          (z1, z, icons, texts[-2:]))
    try: s.quit_game(wait=2)
    except Exception: pass
    srv("stop")
    sql("UPDATE `char` c JOIN login l USING(account_id) SET c.class=0, c.base_level=10, c.job_level=9 WHERE l.userid='%s'" % U)
    sql("UPDATE `char` c JOIN login l USING(account_id) SET c.zeny=248 WHERE l.userid='%s'" % U)
    srv("start"); time.sleep(6)
    s, st, z, bm, names = enter()
    z, icons, texts = talk(s, st, bm[0], 1, z)
    zl, licons, ltexts = talk(s, st, bm[0], 2, z)
    check("6 the spirit of the class: a Novice is told there is no spirit for the class, nothing taken", not licons
          and any("no spirit" in t for t in ltexts), (zl, licons, ltexts[-2:]))
    try: s.quit_game(wait=2)
    except Exception: pass
    srv("stop")
    zdb = sql("SELECT c.zeny FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    check("2 248 zeny: 'not enough money', zeny stays 248, no buff", zdb == "248" and z in (None, 248) and not icons
          and any("249" in t for t in texts), (zdb, z, icons, texts[-3:]))
finally:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
