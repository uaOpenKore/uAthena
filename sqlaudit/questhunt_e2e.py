#!/usr/bin/env python3
"""questhunt_e2e.py <run dir>: hunting quests count the kills (S. 2026-12-01: "квести на полювання не працюють").
The map-server keeps the active quests in quest_log[0 .. avail_quests-1] and the completed ones after them; the kill
counter only looks at that front part.
 1 a completed quest with a LOWER id than the active one (the char-server sends them in id order): a Caramel kill
   still counts for the active 60116 "Hunting Caramels"
 2 completing a quest in play (60115 Hunting Cocos, completequest) swaps it to the back; the quest that takes its
   place must keep its own monsters: after that two Caramel kills count for 60116
4 a hunting quest without objectives (map-wide rAthena targets) does not report done at once 6 a map-wide objective (db/quest_db_targets.txt: 3471, any monster on ein_fild03) counts kills there
 7 ... and not on another map
Test NPC testnpc/questhunt_test.txt (whisper "QHDone" -> completequest 60115), added to the run dir's map conf."""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/testsbr/e2e")
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from elemark_e2e import Stream, load_lengths  # noqa: E402
USER, PW, NAME = "qhunt1", "qhpw01", "QHunter1"
from streak_e2e import Me  # noqa: E402
import streak_e2e  # noqa: E402
import e2elib  # noqa: E402
streak_e2e.chat = lambda sock, text: e2elib.chat(sock, NAME, text)  # Me.cmd / spawn speak as our character
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
CONF = os.path.join(run, "conf/map_athena.conf")
LINE = "npc: %s/testnpc/questhunt_test.txt\n" % SCR
orig = open(CONF).read()

class QMe(Me):
    def __init__(self, *a):
        Me.__init__(self, *a); self.upd = []
    def note(self, pid, p):
        Me.note(self, pid, p)
        if pid == 0x2b5:  # quest objective update: <len>.W <count>.W { <quest>.L <mob>.L <max>.W <cur>.W }
            n = struct.unpack_from("<H", p, 4)[0]
            for k in range(n):
                self.upd.append(struct.unpack_from("<IIHH", p, 6 + k * 12))

def session():
    s = rostub.Session(USER, PW, log=lambda *a: None)
    s.login(); _, r = s.char_enter(); s.select_char(r[1][0][0]); assert s.map_enter()[0] == "ok"
    me = QMe(Stream(s.map_sock, L), s.map_sock, s.aid)
    s.map_sock.sendall(struct.pack("<H", 0x7D)); me.drain(2)
    for c in ("@str -300", "@str 99", "@dex 99", "@heal"):
        me.cmd(c)
    return s, me

def kill(me, mob):
    (m,) = me.spawn(mob, 1)
    for _ in range(40):
        if m in me.dead or me.attack(m) is None:
            break
    me.drain(1.5)
    return m in me.dead

def counts(cid):
    me_q = sql("SELECT quest_id, state, count1 FROM quest WHERE char_id=%s AND quest_id IN (1000, 1001, 60115, 60116) ORDER BY quest_id" % cid)
    return dict((int(l.split()[0]), (l.split()[1], int(l.split()[2]))) for l in me_q.splitlines() if l.strip())

def clean():
    sql("DELETE q FROM quest q JOIN `char` c USING(char_id) JOIN login l USING(account_id) WHERE l.userid='%s'" % USER)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % USER); sql("DELETE FROM login WHERE userid='%s'" % USER)

try:
    srv("stop")
    open(CONF, "w").write(orig + ("" if orig.endswith("\n") else "\n") + LINE)
    clean()
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 99)" % (USER, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % USER))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',1,99,50,9000,9000,500,500,'prt_fild08',170,370,'prontera',150,150)" % (aid, NAME))
    cid = sql("SELECT char_id FROM `char` WHERE name='%s'" % NAME)
    sql("DELETE FROM quest WHERE char_id=%s" % cid)
    # 1: a completed quest with a lower id in front of the active hunt
    sql("INSERT INTO quest (char_id, quest_id, state) VALUES (%s, 1000, '2'), (%s, 60116, '1')" % (cid, cid))
    srv("start"); time.sleep(8)
    s, me = session()
    died = kill(me, 1103)
    s.quit_game(wait=2); srv("stop")
    c = counts(cid)
    check("1 completed quest 1000 in front: a Caramel kill counts for 60116", died and c.get(60116, ("", 0))[1] == 1, (died, c, me.upd))
    # 2: complete 60115 in play, then hunt (server restarted: the char-server writes the logout save asynchronously)
    srv("stop")
    sql("DELETE FROM quest WHERE char_id=%s" % cid)
    sql("INSERT INTO quest (char_id, quest_id, state) VALUES (%s, 60115, '1'), (%s, 60116, '1')" % (cid, cid))
    srv("start"); time.sleep(8)
    s, me = session()
    msg = b"x\0"
    s.map_sock.sendall(struct.pack("<HH", 0x96, 28 + len(msg)) + rostub._fixed("NPC:QHDone", 24) + msg); me.drain(1.5)
    d1 = kill(me, 1103); d2 = kill(me, 1103)
    s.quit_game(wait=2); srv("stop")
    c = counts(cid)
    check("2 60115 completed in play: two Caramel kills count for 60116",
          d1 and d2 and c.get(60115, ("", 0))[0] == "2" and c.get(60116, ("", 0))[1] == 2, (d1, d2, c, me.upd))
    # 3: the quest taken in play (setquest, as the NPCs do), several completed quests in the log, then hunt
    sql("DELETE FROM quest WHERE char_id=%s" % cid)
    sql("INSERT INTO quest (char_id, quest_id, state) VALUES (%s, 1000, '2'), (%s, 1001, '2'), (%s, 60115, '1')" % (cid, cid, cid))
    srv("start"); time.sleep(8)
    s, me = session()
    msg = b"set\0"
    s.map_sock.sendall(struct.pack("<HH", 0x96, 28 + len(msg)) + rostub._fixed("NPC:QHDone", 24) + msg); me.drain(1.5)
    d1 = kill(me, 1103)
    s.quit_game(wait=2); srv("stop")
    c = counts(cid)
    check("3 60116 taken in play (setquest): a Caramel kill counts", d1 and c.get(60116, ("", 0))[1] == 1, (d1, c))
    # 4: a hunting quest with no objectives (3465 Illusion of Labyrinth 100 Kills) is not done right away
    sql("DELETE FROM quest WHERE char_id=%s" % cid)
    sql("INSERT INTO quest (char_id, quest_id, state, count1) VALUES (%s, 3465, '1', 0), (%s, 60116, '1', 50)" % (cid, cid))
    sql("DELETE FROM global_reg_value WHERE char_id=%s AND str IN ('QH_CHK','QH_CHK2')" % cid)
    srv("start"); time.sleep(8)
    s, me = session()
    msg = b"chk\0"
    s.map_sock.sendall(struct.pack("<HH", 0x96, 28 + len(msg)) + rostub._fixed("NPC:QHDone", 24) + msg); me.drain(1.5)
    s.quit_game(wait=2); srv("stop")
    v = sql("SELECT value FROM global_reg_value WHERE char_id=%s AND str='QH_CHK'" % cid)
    check("4 a hunting quest without objectives is not done at once (checkquest HUNTING = 0)", v == "10", v)
    v2 = sql("SELECT value FROM global_reg_value WHERE char_id=%s AND str='QH_CHK2'" % cid)
    check("5 60116 with 50 of 50 Caramels: checkquest(60116,HUNTING) = 2 (HUNTING is a real constant)", v2 == "12", v2)
    # 6: a map-wide objective (3471 Subjugation-Einbroch Field-2: 80 of any monster on ein_fild03, quest_db_targets.txt)
    sql("DELETE FROM quest WHERE char_id=%s" % cid)
    sql("INSERT INTO quest (char_id, quest_id, state) VALUES (%s, 3471, '1')" % cid)
    sql("UPDATE `char` SET last_map='ein_fild03', last_x=200, last_y=200 WHERE char_id=%s" % cid)
    srv("start"); time.sleep(8)
    s, me = session()
    d1 = kill(me, 1002); d2 = kill(me, 1113)  # a Poring and a Drops: neither lives there, any monster counts
    s.quit_game(wait=2); srv("stop")
    c6 = sql("SELECT count1 FROM quest WHERE char_id=%s AND quest_id=3471" % cid)
    check("6 map-wide objective: two kills of any monster on ein_fild03 count for 3471", d1 and d2 and c6 == "2", (d1, d2, c6))
    # 7: the same kills on another map do not count
    sql("UPDATE `char` SET last_map='prt_fild08', last_x=170, last_y=370 WHERE char_id=%s" % cid)
    srv("start"); time.sleep(8)
    s, me = session()
    d1 = kill(me, 1002)
    s.quit_game(wait=2); srv("stop")
    c7 = sql("SELECT count1 FROM quest WHERE char_id=%s AND quest_id=3471" % cid)
    check("7 a kill on another map does not count for it", d1 and c7 == "2", (d1, c7))
finally:
    srv("stop"); open(CONF, "w").write(orig)
    clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
