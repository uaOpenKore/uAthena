#!/usr/bin/env python3
"""platkeep_e2e.py <run dir>: platinum (quest) skills lost by a skill reset come back on login (S. 2026-12-02).
The restore used to sit under an OnPCLoginEvent label of its own NPC, which never fires with event_script_type 0;
now OnPCLoginEvent calls F_PlatRestore. Only skills of the character's own job line come back, so a reborn
High Novice does not get its old Swordman/Knight skills until it is a Swordman/Knight again.
 1 Knight with 144 + 1001 recorded and missing: both restored
 2 High Novice with the same record: nothing restored, the record is kept
 3 Lord Knight with the same record: both restored
 4 Mage with 144 recorded: not restored
 5 backfill: a Knight that has 145 but no record gets it recorded"""
import os, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
U, N, PW = "platk1", "PlatKeep1", "pkpw01"
SK_144, SK_145, SK_1001 = 1 << 2, 1 << 3, 1 << 17  # bit = index in the F_PlatRecord list
def cid(): return sql("SELECT char_id FROM `char` WHERE name='%s'" % N)
def clean():
    sql("DELETE r FROM global_reg_value r JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE s FROM skill s JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def setup(cls, mask, skills=()):
    """Server must be stopped: set the class, the record and the learned skills."""
    c = cid()
    sql("UPDATE `char` SET class=%d, job_level=50 WHERE char_id=%s" % (cls, c))
    sql("DELETE FROM global_reg_value WHERE char_id=%s AND str IN ('PLATINUM_SK0','PLATINUM_SK1')" % c)
    if mask: sql("INSERT INTO global_reg_value (char_id,str,value,type,account_id) VALUES (%s,'PLATINUM_SK0','%d',3,0)" % (c, mask))
    sql("DELETE FROM skill WHERE char_id=%s" % c)
    for s in skills: sql("INSERT INTO skill (char_id,id,lv) VALUES (%s,%d,1)" % (c, s))
    # Spent skill points: with skillup_limit a 2nd job that spent too few is given the Novice tree,
    # which would drop the Swordman skills on the next recalculation.
    base = [(1, 9)] + ([(i, 10) for i in range(2, 9)] if cls in (7, 4008) else [])
    for s, lv in base: sql("INSERT INTO skill (char_id,id,lv) VALUES (%s,%d,%d)" % (c, s, lv))
def skills():
    return set(int(x) for x in sql("SELECT id FROM skill WHERE char_id=%s" % cid()).split() if x)
def mask():
    return int(sql("SELECT value FROM global_reg_value WHERE char_id=%s AND str='PLATINUM_SK0'" % cid()) or 0)
def login():
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    time.sleep(4)  # OnPCLoginEvent sleeps 1.5 s before it ends
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(2)
def case(cls, m, have=()):
    srv("stop"); setup(cls, m, have); srv("start"); time.sleep(15); login()
    srv("stop")  # the char-server writes asynchronously: read after its final flush
    return skills(), mask()
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',7,99,50,4000,4000,500,500,'prontera',156,191,'prontera',156,191)" % (aid, N))
    sk, m = case(7, SK_144 | SK_1001)
    check("1 Knight: 144 and 1001 restored", {144, 1001} <= sk, (sk, m))
    sk, m = case(4001, SK_144 | SK_1001)
    check("2 High Novice: nothing restored, record kept", not ({144, 1001} & sk) and m == SK_144 | SK_1001, (sk, m))
    sk, m = case(4008, SK_144 | SK_1001)
    check("3 Lord Knight: 144 and 1001 restored", {144, 1001} <= sk, (sk, m))
    sk, m = case(2, SK_144)
    check("4 Mage: Swordman's 144 not restored", 144 not in sk and m == SK_144, (sk, m))
    sk, m = case(7, 0, (145,))
    check("5 backfill: Knight's learned 145 gets recorded", m == SK_145 and 145 in sk, (sk, m))
finally:
    srv("stop"); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
