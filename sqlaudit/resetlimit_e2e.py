#!/usr/bin/env python3
"""resetlimit_e2e.py <run dir>: the Reset Girl: 10 skill resets + 10 stat resets per job, in char variables (S. 2026-11-30).
 0 the Reset Girl greets with 'skills 10 of 10, stats 10 of 10'
 1 a skill reset: the dialog warns 'skills 9 of 10' before, 5000 zeny taken
 2 the Neuralizer does not count; in the DB RESET_SKILL_USED = 1, no stat counter, RESET_JOB = class + 1
 3 skills 10/10 used, stats 9/10 (S. 2026-12-01: after the 10 every reset costs 100,000): the greeting asks
   100,000z for skills and 105,000z for 'Reset Both'; 'Reset Both' takes 105,000
 4 stats now used up too: a stat reset takes 100,000
 5 in the DB: RESET_SKILL_USED 11, RESET_STAT_USED 11
 6 a job change (Swordman -> Knight): the greeting shows a fresh 10 of 10 / 10 of 10"""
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
L = load_lengths()
U, N, PW = "rstlim01", "RstLim01", "rlpw01"

def zeny_of(pk, z):
    for pid, p in pk:
        if pid == 0xb1 and struct.unpack_from("<H", p, 2)[0] == 20: z = struct.unpack_from("<i", p, 4)[0]
    return z

def dialog(s, st, npc, answers, z):
    """click the NPC and walk the dialog: 'next' on every next button, the menu answers in order; -> (zeny, texts)"""
    texts, pk = [], []
    answers = list(answers)
    s.map_sock.sendall(struct.pack("<HIB", 0x90, npc, 1))
    for _ in range(12):
        got = list(st.packets(1.2))
        pk += got
        texts += [p[8:].split(b"\0")[0].decode("cp1251", "replace") for pid, p in got if pid == 0xb4]
        ids = [pid for pid, p in got]
        if 0xb6 in ids:
            s.map_sock.sendall(struct.pack("<HI", 0x146, npc)); pk += list(st.packets(1)); break
        if 0xb7 in ids:
            s.map_sock.sendall(struct.pack("<HIB", 0xb8, npc, answers.pop(0) if answers else 255))
        elif 0xb5 in ids:
            s.map_sock.sendall(struct.pack("<HI", 0xb9, npc))
        elif not got:
            break
    return zeny_of(pk, z), texts  # z itself when no zeny update came (nothing taken)

def use_item(s, st, index, aid, z):
    s.map_sock.sendall(struct.pack("<H", 0x9f) + b"\0" * 2 + struct.pack("<H", index) + b"\0" * 4 + struct.pack("<I", aid))
    pk = list(st.packets(2))
    return [p[4:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0x8e]

def enter():
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L); pk = list(st.packets(3))
    z = zeny_of(pk, None)
    ids = set(struct.unpack_from("<I", p, 2)[0] for pid, p in pk if pid in (0x78, 0x7c, 0x22a, 0x22b))
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    names = {}
    for pid, p in st.packets(2):
        if pid == 0x95: names[struct.unpack_from("<I", p, 2)[0]] = p[6:30].split(b"\0")[0].decode("latin-1")
    girl = [i for i, n in names.items() if n.startswith("Reset Girl")]
    return s, st, z, (girl[0] if girl else 0)

def reg(name):
    return sql("SELECT r.value FROM global_reg_value r JOIN `char` c USING(char_id) WHERE c.name='%s' AND r.str='%s' AND r.type=3" % (N, name))

def quit(s):
    try: s.quit_game(wait=2)
    except Exception: pass

try:
    srv("stop")
    sql("DELETE r FROM global_reg_value r JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',1,50,30,500000,500,500,50,50,'prontera',150,190,'prontera',150,190)" % (aid, N))
    cid = sql("SELECT char_id FROM `char` WHERE name='%s'" % N)
    sql("INSERT INTO inventory (char_id, nameid, amount, identify) VALUES (%s, 12213, 1, 1)" % cid)
    srv("start"); time.sleep(8)
    s, st, z, girl = enter()
    z1, texts = dialog(s, st, girl, [1, 1], z)  # Reset Skills, Yes
    allt = " ".join(texts)
    check("0 the greeting: skills 10 of 10, stats 10 of 10", "skills ^0000FF10^000000 of 10, stats ^0000FF10^000000 of 10" in allt, texts[:8])
    check("1 a skill reset: warned 'skills 9 of 10' before, 5000 zeny taken", "skills 9 of 10, stats 10 of 10" in allt and z1 == z - 5000, (z, z1, texts[-4:]))
    use_item(s, st, 2, aid, z1)  # the Neuralizer: a skill reset that does not count
    quit(s); srv("stop")
    check("2 the DB: RESET_SKILL_USED 1 (the Neuralizer not counted), no stat counter, RESET_JOB 2, the Neuralizer used",
          reg("RESET_SKILL_USED") == "1" and reg("RESET_STAT_USED") in ("", "0") and reg("RESET_JOB") == "2"
          and sql("SELECT COUNT(*) FROM inventory WHERE char_id=%s AND nameid=12213" % cid) == "0",
          (reg("RESET_SKILL_USED"), reg("RESET_STAT_USED"), reg("RESET_JOB")))
    for k, v in (("RESET_SKILL_USED", 10), ("RESET_STAT_USED", 9)):
        sql("DELETE FROM global_reg_value WHERE char_id=%s AND type=3 AND str='%s'" % (cid, k))
        sql("INSERT INTO global_reg_value (char_id, str, value, type, account_id) VALUES (%s,'%s','%d',3,0)" % (cid, k, v))  # char vars: account_id 0
    srv("start"); time.sleep(8)
    s, st, z, girl = enter()
    z = int(sql("SELECT zeny FROM `char` WHERE char_id=%s" % cid))
    z1, texts = dialog(s, st, girl, [3, 1], z)  # Reset Both, Yes
    allt = " ".join(texts)
    check("3 skills used up: greeting 100,000z / 105,000z, 'Reset Both' takes 105,000",
          "Reset Skills: 100,000z" in allt and "Reset Both: 105,000z" in allt and z1 == z - 105000, (z, z1, texts[:6]))
    z2, texts = dialog(s, st, girl, [2, 1], z1)  # Reset Stats, Yes
    allt = " ".join(texts)
    check("4 stats used up too: a stat reset takes 100,000", "Reset Stats: 100,000z" in allt and z2 == z1 - 100000, (z1, z2, texts[-4:]))
    quit(s); srv("stop")
    check("5 the DB: RESET_SKILL_USED 11, RESET_STAT_USED 11", reg("RESET_SKILL_USED") == "11" and reg("RESET_STAT_USED") == "11",
          (reg("RESET_SKILL_USED"), reg("RESET_STAT_USED")))
    sql("UPDATE `char` SET class=7 WHERE char_id=%s" % cid)  # a job change: Swordman -> Knight
    srv("start"); time.sleep(8)
    s, st, z, girl = enter()
    z1, texts = dialog(s, st, girl, [4], z)  # Quit
    check("6 a job change: a fresh 10 of 10 / 10 of 10", "skills ^0000FF10^000000 of 10, stats ^0000FF10^000000 of 10" in " ".join(texts), texts[:8])
    quit(s); srv("stop")
finally:
    srv("stop")
    sql("DELETE r FROM global_reg_value r JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
