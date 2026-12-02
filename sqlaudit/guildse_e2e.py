#!/usr/bin/env python3
"""guildse_e2e.py <run dir>: WoE SE castles and guild dungeons (S. 2026-12-02: no chests in the Arunafeltz castles,
arug_dun01 empty).
 1 a restart brings back the unopened treasure chests: castle 29 (arug_cas01) owned, $treasure_arug_cas01 = 3 ->
   3 Treasure Chests (1943 / 1324) in the treasure room after OnAgitInit2
 2 arug_dun01 has monsters (Banshee Master 1974 / Beholder Master 1975 / Aunoe 1796 / Necromancer 1870 / Fanat 1797)
 3 schg_dun01 too (Hell Apocalypse 1978 / Zakudam 1979 / Heavy Metaling 1977 / Cobalt Mineral 1976)
 4 / 5 the Illusion dungeons pay_d03_i / gef_d01_i have their monsters (npc/mobs_uaro/dungeons/illusion.txt)"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths  # noqa: E402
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
U, N, PW = "gse01", "GuildSE01", "gsepw1"
def clean():
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
import e2elib  # noqa: E402
class Me:
    def __init__(self):
        self.s = rostub.Session(U, PW, log=lambda *a: None); self.s.login(); self.s.char_enter(); self.s.select_char(0)
        assert self.s.map_enter()[0] == "ok"
        self.st = Stream(self.s.map_sock, L); self.s.map_sock.sendall(struct.pack("<H", 0x7d))
        self.seen = {}; self.pump(4)
    def pump(self, secs):
        for pid, p in self.st.packets(secs):
            if pid == 0x91:
                self.seen = {}; self.s.map_sock.sendall(struct.pack("<H", 0x7d))
            if pid in (0x78, 0x7c, 0x22a, 0x22b):
                cls = struct.unpack_from("<H", p, 20 if pid == 0x7c else 14)[0]
                self.seen[struct.unpack_from("<I", p, 2)[0]] = cls
    def mobs_at(self, mapname, x, y):
        e2elib.chat(self.s.map_sock, N, "@warp %s %d %d" % (mapname, x, y)); self.pump(5)
        return list(self.seen.values())
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 99)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,99,10,9000,9000,100,100,'prontera',150,150,'prontera',150,150)" % (aid, N))
    sql("DELETE FROM guild_castle WHERE castle_id=29")
    sql("INSERT INTO guild_castle (castle_id, guild_id, economy) VALUES (29, 1, 30)")
    sql("DELETE FROM mapreg WHERE varname='$treasure_arug_cas01'")
    sql("INSERT INTO mapreg (varname, `index`, value) VALUES ('$treasure_arug_cas01', 0, '3')")
    srv("start"); time.sleep(10)
    me = Me()
    m = me.mobs_at("arug_cas01", 254, 366)
    chests = [c for c in m if c in (1943, 1324)]
    check("1 restart: the 3 unopened chests are back in arug_cas01", len(chests) == 3, m)
    m = []
    for _ in range(6):  # random cells: 89 monsters on a big map, the view is 14 cells
        m += me.mobs_at("arug_dun01", 0, 0)
    check("2 arug_dun01 has its monsters", any(c in (1974, 1975, 1796, 1870, 1797) for c in m), m)
    m = []
    for _ in range(6):
        m += me.mobs_at("schg_dun01", 0, 0)
    check("3 schg_dun01 has its monsters", any(c in (1976, 1977, 1978, 1979) for c in m), m)
    m = []
    for _ in range(6):
        m += me.mobs_at("pay_d03_i", 0, 0)
    check("4 Illusion of Moonlight (pay_d03_i) has its monsters", any(c in (3759, 3760, 3761, 3762, 3763, 3765) for c in m), m)
    m = []
    for _ in range(6):
        m += me.mobs_at("gef_d01_i", 0, 0)
    check("5 Illusion of Vampire (gef_d01_i) has its monsters", any(c in (3750, 3751, 3752, 3753, 3754, 3755) for c in m), m)
    try: me.s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop"); clean()
    sql("DELETE FROM guild_castle WHERE castle_id=29"); sql("DELETE FROM mapreg WHERE varname='$treasure_arug_cas01'")
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
