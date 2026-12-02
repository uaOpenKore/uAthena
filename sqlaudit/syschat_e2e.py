#!/usr/bin/env python3
"""syschat_e2e.py <run dir>: the server's own chat lines (@command replies, help) in the player's language (S. 2026-12-02:
"нужны переводы системных сообщений и хелпов, которые сервер пишет в чат"). They go through the same dictionaries as
the NPC dialogs: an exact entry, or an entry with printf specifiers used as a template ("Base Level: %d ..." matches
"Base Level: 5 ..." and the numbers go into the translation). The test writes a throwaway db/lang_be.txt.
 1 #lang Belarusian: @exp ("%d (%.3f%%)" template) arrives translated, with the numbers
 2 #lang Belarusian: @uptime (msg_athena 245, "%ld") arrives translated
 3 a line without an entry (@time) stays English
 4 an English player gets @exp in English"""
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
U, N, PW = "syschat1", "SysChat1", "scpw01"
DICT = os.path.join(run, "db", "lang_be.txt")
DICT_TEXT = ("Base Level: %d (%.3f%%) | Job Level: %d (%.3f%%)\tБазавы ўзровень: %d (%.3f%%) | Узровень прафесіі: %d (%.3f%%)\n"
             "Server Uptime: %ld days, %ld hours, %ld minutes, %ld seconds.\tСервер працуе: %ld дз., %ld гадз., %ld хв., %ld с.\n")
def clean():
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s'" % U)
    sql("DELETE r FROM global_reg_value r JOIN `char` c USING(char_id) JOIN login l ON c.account_id=l.account_id WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def commands(*cmds):
    """Login, type each command in the chat; returns the 0x8e lines (bytes) the server wrote back."""
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L)
    list(st.packets(3))
    lines = []
    for c in cmds:
        text = ("%s : %s" % (N, c)).encode() + b"\0"
        s.map_sock.sendall(struct.pack("<HH", 0xf3, 4 + len(text)) + text)
        for pid, p in st.packets(1.5):
            if pid == 0x8e: lines.append(p[4:].split(b"\0")[0])
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(1)
    return lines
try:
    srv("stop"); clean()
    open(DICT, "wb").write(DICT_TEXT.encode("cp1251"))
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 1)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,5,1,40,40,10,10,'new_zone01',60,111,'new_zone01',60,111)" % (aid, N))
    sql("INSERT INTO global_reg_value (char_id,str,value,type,account_id) VALUES (0,'#lang','32',2,%d)" % aid)
    srv("start"); time.sleep(15)
    out = commands("@exp", "@uptime", "@time")
    be = [x.decode("cp1251", "replace") for x in out]
    check("1 Belarusian @exp: translated with the numbers", "Базавы ўзровень: 5 (0.000%) | Узровень прафесіі: 1 (0.000%)" in be, be)
    check("2 Belarusian @uptime: translated", any(x.startswith("Сервер працуе: 0 дз., 0 гадз., ") for x in be), be)
    check("3 a line without an entry stays English", any("Server time" in x or "time" in x.lower() for x in be if x.isascii()), be)
    srv("stop"); sql("DELETE r FROM global_reg_value r WHERE r.account_id=%d AND r.str='#lang'" % aid); srv("start"); time.sleep(15)
    en = [x.decode("cp1251", "replace") for x in commands("@exp")]
    check("4 English player: @exp in English", "Base Level: 5 (0.000%) | Job Level: 1 (0.000%)" in en, en)
finally:
    srv("stop"); clean()
    try: os.remove(DICT)
    except OSError: pass
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
