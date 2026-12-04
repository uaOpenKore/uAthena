#!/usr/bin/env python3
"""lang_e2e.py <run dir>: NPC dialogs in the player's language from db/lang_ua.txt / db/lang_ru.txt (S. 2026-12-02).
 1 an English player (#gl_lang 0, #gl_ru 0) gets the script's English
 2 #gl_ru 1: mes lines with a dictionary entry come in Russian, the others stay English; select options one by one
 3 #gl_lang 1: the Ukrainian dictionary
Test NPC testnpc/lang_test.txt; the test entries are appended to the dictionaries for the run and taken out after."""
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
U, N, PW = "langt1", "LangTest1", "lgpw01"
CONF = os.path.join(run, "conf/map_athena.conf")
orig = open(CONF).read()
DICT = {"ua": os.path.join(run, "db/lang_ua.txt"), "ru": os.path.join(run, "db/lang_ru.txt")}
saved = {k: (open(p, "rb").read() if os.path.exists(p) else None) for k, p in DICT.items()}
ADD = {"ua": "Hello, traveller.\tВітаю, мандрівнику.\nYes, please.\tТак, будь ласка.\n",
       "ru": "Hello, traveller.\tПриветствую, путник.\nYes, please.\tДа, пожалуйста.\nNo thanks.\tНет, спасибо.\n"}
def clean():
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def talk():
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L); s.map_sock.sendall(struct.pack("<H", 0x7d))
    ids = [struct.unpack_from("<I", p, 2)[0] for pid, p in st.packets(3) if pid in (0x78, 0x7c)]
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    nid = 0
    for pid, p in st.packets(2):
        if pid == 0x95 and p[6:30].split(b"\0")[0] == b"LangTest": nid = struct.unpack_from("<I", p, 2)[0]
    s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
    texts, menus = [], []
    for _ in range(10):
        got = list(st.packets(1.2))
        if not got: break
        for pid, p in got:
            if pid == 0xb4: texts.append(p[8:].split(b"\0")[0].decode("cp1251"))
            if pid == 0xb7: menus.append(p[8:].split(b"\0")[0].decode("cp1251")); s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, 2))
            if pid == 0xb5: s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
            if pid == 0xb6: s.map_sock.sendall(struct.pack("<HI", 0x146, nid))
    try: s.quit_game(wait=2)
    except Exception: pass
    return texts, menus
def setlang(lang, ru):
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s' AND r.str IN ('#gl_lang','#gl_ru')" % U)
    aid = sql("SELECT account_id FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO global_reg_value (char_id, str, value, type, account_id) VALUES (0,'#gl_lang','%d',2,%s),(0,'#gl_ru','%d',2,%s)" % (lang, aid, ru, aid))
try:
    srv("stop"); clean()
    for k, p in DICT.items():
        open(p, "ab").write(ADD[k].encode("cp1251"))
    open(CONF, "w").write(orig + ("" if orig.endswith("\n") else "\n") + "npc: %s/testnpc/lang_test.txt\n" % SCR)
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,10,10,100,100,10,10,'prontera',152,147,'prontera',150,150)" % (aid, N))
    setlang(0, 0); srv("start"); time.sleep(10)
    t, m = talk()
    check("1 English player: the script's English", "Hello, traveller." in t and m == ["Yes, please.:No thanks."], (t, m))
    srv("stop"); setlang(0, 1); srv("start"); time.sleep(10)
    t, m = talk()
    check("2 #gl_ru: Russian where the dictionary has it, English elsewhere, options one by one",
          "Приветствую, путник." in t and "Not in the dictionary." in t and m == ["Да, пожалуйста.:Нет, спасибо."], (t, m))
    srv("stop"); setlang(1, 0); srv("start"); time.sleep(10)
    t, m = talk()
    check("3 #gl_lang 1: Ukrainian", "Вітаю, мандрівнику." in t and len(m) == 1 and m[0].startswith("Так, будь ласка.:"), (t, m))  # option 2: as the real dictionary has it
finally:
    srv("stop"); open(CONF, "w").write(orig); clean()
    for k, p in DICT.items():
        if saved[k] is None:
            os.path.exists(p) and os.remove(p)
        else:
            open(p, "wb").write(saved[k])
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
