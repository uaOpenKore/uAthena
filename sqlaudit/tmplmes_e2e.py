#!/usr/bin/env python3
"""tmplmes_e2e.py <run dir>: NPC lines built from pieces in the player's language (S. 2026-12-03: the Card Exchanger's
"If you give me 20 of any cards" stayed English). mes and select options go through the dictionary like the system chat
lines: the exact entry, else a template entry ("...%s...") with the values put in. The test writes a throwaway
db/lang_be.txt and the test NPC npc_test/tmplprobe.txt.
 1 #lang Belarusian: the mes built from pieces arrives translated, with the number
 2 #lang Belarusian: the select option built from pieces arrives translated, with the number; "No, thanks." exact
 3 a line without an entry stays English
 4 an English player gets the English lines"""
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
U, N, PW = "tmplmes1", "TmplMes1", "tmpw01"
DICT = os.path.join(run, "db", "lang_be.txt")
DICT_TEXT = ("If you give me ^FF0000%s^000000 of any cards,\tКалі дасі мне ^FF0000%s^000000 любых карт,\n"
             "I have %s cards to trade.\tУ мяне ёсць %s карт для абмену.\n"
             "No, thanks.\tНе, дзякуй.\n")
def clean():
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def talk():
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L)
    ids = [struct.unpack_from("<I", p, 2)[0] for pid, p in st.packets(3) if pid in (0x78, 0x7c)]
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    nid = 0
    for pid, p in st.packets(2):
        if pid == 0x95 and p[6:30].split(b"\0")[0].startswith(b"TmplProbe"): nid = struct.unpack_from("<I", p, 2)[0]
    s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
    texts, menus = [], []
    for _ in range(5):
        for pid, p in st.packets(1.0):
            if pid == 0xb4: texts.append(p[8:].split(b"\0")[0].decode("cp1251"))
            if pid == 0xb7: menus.append(p[8:].split(b"\0")[0].decode("cp1251")); s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, 2))
            if pid == 0xb5: s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
            if pid == 0xb6: s.map_sock.sendall(struct.pack("<HI", 0x146, nid))
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(1)
    return texts, menus
try:
    srv("stop"); clean()
    open(DICT, "wb").write(DICT_TEXT.encode("cp1251"))
    subprocess.run(["cp", os.path.join(SP, "npc_test", "tmplprobe.txt"), os.path.join(run, "e2e_npc", "tmplprobe.txt")])
    MC = os.path.join(run, "conf", "import", "map_conf.txt")
    if "tmplprobe.txt" not in open(MC).read():
        open(MC, "a").write("npc: e2e_npc/tmplprobe.txt\n")
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,5,1,40,40,10,10,'new_zone01',61,111,'new_zone01',61,111)" % (aid, N))
    sql("INSERT INTO global_reg_value (char_id,str,value,type,account_id) VALUES (0,'#lang','32',2,%d)" % aid)
    srv("start"); time.sleep(15)
    t, m = talk()
    check("1 Belarusian: the mes from pieces translated with the number", "Калі дасі мне ^FF000020^000000 любых карт," in t, t)
    check("2 Belarusian: the select option from pieces translated, the exact one too",
          m[:1] == ["У мяне ёсць 20 карт для абмену.:Не, дзякуй."], m)
    check("3 a line without an entry stays English", "Plain line without an entry." in t, t)
    srv("stop"); sql("DELETE FROM global_reg_value WHERE account_id=%d AND str='#lang'" % aid); srv("start"); time.sleep(15)
    t, m = talk()
    check("4 an English player: English", "If you give me ^FF000020^000000 of any cards," in t
          and m[:1] == ["I have 20 cards to trade.:No, thanks."], (t, m))
finally:
    srv("stop"); clean()
    try: os.remove(DICT)
    except OSError: pass
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
