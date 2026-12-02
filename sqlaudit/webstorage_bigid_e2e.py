#!/usr/bin/env python3
"""webstorage_bigid_e2e.py <run dir>: a web item request on rows whose id is above 2^31 (S. 2026-12-02).
`inventory`.`id` is INT UNSIGNED and the stand's (a prod copy) is past 4.2e9. ws_take read the ids with atoi
(-> a negative int), so the DELETE/UPDATE hit no row while the request still counted the item as taken: the
destination got it and the source kept it - a duplicate made by the site.
 1 move inventory -> storage of a Knife whose inventory row id is 4200000777: the row is gone, storage has it
 2 move 3 of a stack of 5 Red Potions (row id 4200000778): 2 stay in the inventory, 3 in the storage"""
import os, subprocess, sys, time
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
U, N = "wsbig1", "WsBig1"
def clean():
    aid = sql("SELECT account_id FROM login WHERE userid='%s'" % U)
    if aid:
        sql("DELETE FROM storage WHERE account_id=%s" % aid)
        sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.account_id=%s" % aid)
        sql("DELETE FROM web_storage_request WHERE account_id=%s" % aid)
        sql("DELETE FROM `char` WHERE account_id=%s" % aid); sql("DELETE FROM login WHERE account_id=%s" % aid)
def wait(rid, secs=30):
    end = time.time() + secs
    while time.time() < end:
        st = sql("SELECT status FROM web_storage_request WHERE id=%d" % rid)
        if st and st != "0": return st
        time.sleep(1)
    return sql("SELECT status FROM web_storage_request WHERE id=%d" % rid)
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', 'wspw01', 'M', 'a@a.com')" % U)
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,last_map,save_map) VALUES (%d,0,'%s','prontera','prontera')" % (aid, N))
    cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % N))
    sql("INSERT INTO inventory (id,char_id,nameid,amount,identify) VALUES (4200000777,%d,1201,1,1)" % cid)
    sql("INSERT INTO inventory (id,char_id,nameid,amount,identify) VALUES (4200000778,%d,501,5,1)" % cid)
    srv("start"); time.sleep(3)
    sql("INSERT INTO web_storage_request (account_id,char_id,op,src,dst,nameid,amount) VALUES (%d,%d,'move','inventory','storage',1201,1)" % (aid, cid))
    r1 = int(sql("SELECT MAX(id) FROM web_storage_request"))
    st1 = wait(r1)
    inv1 = sql("SELECT COUNT(*) FROM inventory WHERE char_id=%d AND nameid=1201" % cid)
    sto1 = sql("SELECT COUNT(*) FROM storage WHERE account_id=%d AND nameid=1201" % aid)
    check("1 the knife moved: inventory 0, storage 1 (no duplicate)", st1 == "1" and inv1 == "0" and sto1 == "1", (st1, inv1, sto1))
    sql("INSERT INTO web_storage_request (account_id,char_id,op,src,dst,nameid,amount) VALUES (%d,%d,'move','inventory','storage',501,3)" % (aid, cid))
    r2 = int(sql("SELECT MAX(id) FROM web_storage_request"))
    st2 = wait(r2)
    inv2 = sql("SELECT COALESCE(SUM(amount),0) FROM inventory WHERE char_id=%d AND nameid=501" % cid)
    sto2 = sql("SELECT COALESCE(SUM(amount),0) FROM storage WHERE account_id=%d AND nameid=501" % aid)
    check("2 3 of 5 potions moved: inventory 2, storage 3", st2 == "1" and inv2 == "2" and sto2 == "3", (st2, inv2, sto2))
finally:
    srv("stop"); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
