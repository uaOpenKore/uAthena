#!/usr/bin/env python3
"""lang_override_e2e.py <run dir>: a dictionary entry for one NPC or one gender (S. 2026-12-04: the same English line can
need different translations -- Ukrainian/Russian verbs agree with the player's gender, a word means one thing to one
NPC). Keys, tried in this order before the plain text: "<NPC unique name>::~f::<text>" (female player),
"<NPC unique name>::<text>", "~f::<text>" (female player), "<text>". Mes lines and menu options. The test writes a
throwaway Belarusian dictionary (cp1251) and removes it at the end.
 1 male player, NPC a: the plain translation
 2 female player, NPC a: the ~f:: translation (line and menu option)
 3 male player, NPC b: the NPC's own translation
 4 female player, NPC b: the NPC's own female translation, else its own one
 5 an English player sees English"""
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
ACC = [("langom", "LangOverM", "M"), ("langof", "LangOverF", "F"), ("langoe", "LangOverE", "M")]
PW = "lopw01"
DICT = os.path.join(run, "db", "lang_be.txt")
B = lambda s: s.encode("cp1251")
DICT_TEXT = ("Ready?\tГатовы?\nYes\tТак\nDone.\tГатова.\n"
             "~f::Ready?\tГатовая?\n~f::Yes\tТак, гатовая\n"
             "LangOverB::Ready?\tБ: гатовы?\nLangOverB::~f::Ready?\tБ: гатовая?\n")
def clean():
    for u, n, _ in ACC:
        sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s'" % u)
        sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u); sql("DELETE FROM login WHERE userid='%s'" % u)
def talk(user, npc):
    """Login, click the NPC, pick option 1; returns (texts, menus) raw."""
    s = rostub.Session(user, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L)
    ids = [struct.unpack_from("<I", p, 2)[0] for pid, p in st.packets(3) if pid in (0x78, 0x7c)]
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    nid = 0
    for pid, p in st.packets(2):
        if pid == 0x95 and p[6:30].split(b"\0")[0] == npc: nid = struct.unpack_from("<I", p, 2)[0]
    s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
    texts, menus = [], []
    try:
        for _ in range(4):
            for pid, p in st.packets(1.0):
                if pid == 0xb4: texts.append(p[8:].split(b"\0")[0])
                if pid == 0xb7: menus.append(p[8:].split(b"\0")[0]); s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, 1))
                if pid == 0xb5: s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
                if pid == 0xb6: s.map_sock.sendall(struct.pack("<HI", 0x146, nid))
    except ConnectionError:
        pass
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(1)
    return texts, menus
try:
    srv("stop"); clean()
    open(DICT, "wb").write(B(DICT_TEXT))
    subprocess.run(["cp", os.path.join(SP, "npc_test", "langover.txt"), os.path.join(run, "e2e_npc", "langover.txt")])
    MC = os.path.join(run, "conf", "import", "map_conf.txt")
    if "langover.txt" not in open(MC).read():
        open(MC, "a").write("npc: e2e_npc/langover.txt\n")
    for u, n, sex in ACC:
        sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', '%s', 'a@a.com')" % (u, PW, sex))
        aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % u))
        sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
            "VALUES (%d,0,'%s',0,5,1,40,40,10,10,'new_zone01',60,111,'new_zone01',60,111)" % (aid, n))
        if u != "langoe":
            sql("INSERT INTO global_reg_value (char_id,str,value,type,account_id) VALUES (0,'#lang','32',2,%d)" % aid)
    srv("start"); time.sleep(15)
    t, m = talk("langom", b"LangOverA")
    check("1 male, NPC a: plain line", t[:1] == [B("Гатовы?")], (t, m))
    check("1 male, NPC a: plain option", m[:1] == [B("Так:No")], m)
    t, m = talk("langof", b"LangOverA")
    check("2 female, NPC a: ~f:: line", t[:1] == [B("Гатовая?")], (t, m))
    check("2 female, NPC a: ~f:: option", m[:1] == [B("Так, гатовая:No")], m)
    check("2 no female entry: the plain one", B("Гатова.") in t, t)
    t, m = talk("langom", b"LangOverB")
    check("3 male, NPC b: its own line", t[:1] == [B("Б: гатовы?")], (t, m))
    t, m = talk("langof", b"LangOverB")
    check("4 female, NPC b: its own female line", t[:1] == [B("Б: гатовая?")], (t, m))
    check("4 female, NPC b: no own option, the ~f:: one", m[:1] == [B("Так, гатовая:No")], m)
    t, m = talk("langoe", b"LangOverA")
    check("5 English player: English", t[:1] == [b"Ready?"] and m[:1] == [b"Yes:No"], (t, m))
finally:
    srv("stop"); clean()
    try: os.remove(DICT)
    except OSError: pass
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
