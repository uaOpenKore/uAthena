#!/usr/bin/env python3
"""langfirst_e2e.py <run dir>: a new character's first login asks for the NPC dialog language (S. 2026-12-02).
BornRok sends its UI language in map-login byte 8 (capability bit 1 in the BRK byte); the server opens the
Sorceress language choice on the first login of a level-1 Novice and marks the client's language in the menu.
 The Sorceress talks English only (S. 2026-12-03: nolang, language names in English, no dictionary on her lines).
 1 BornRok in Ukrainian (index 2): the question in English, menu "Ukrainian (client language)", choice 2 -> #gl_lang 1
 2 the next login of the same character: no dialog
 3 BornRok in German (index 7): the intro names German (English until it is translated), no mark; Close keeps EN
 4 the original client (no BRK): the same question without marks; choice 3 -> #gl_ru 1
 5 a level 2 character is not asked
 6 the Sorceress NPC itself (no argument) offers the plain menu, in English for a Russian player too
 7 uOK210 ("UOK" mark, Russian index 3): Russian marked, the map-server logs the client as uOK210 r1"""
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
U, N, PW = "langf1", "LangFirst1", "lfpw01"
BRK = lambda cap: b"BRK" + bytes([cap])
def clean():
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s'" % U)
    sql("DELETE r FROM global_reg_value r JOIN `char` c USING(char_id) JOIN login l ON c.account_id=l.account_id WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def reg(name):
    return sql("SELECT r.value FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s' AND r.str='%s'" % (U, name)) or "0"
def charreg(name):
    return sql("SELECT r.value FROM global_reg_value r JOIN `char` c USING(char_id) WHERE c.name='%s' AND r.str='%s'" % (N, name)) or "0"
def reset_asked():
    sql("DELETE r FROM global_reg_value r JOIN `char` c USING(char_id) WHERE c.name='%s' AND r.str='lang_asked'" % N)
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s' AND r.str IN ('#gl_lang','#gl_ru')" % U)
def talk_sorceress(choice):
    """Login as is, click the Sorceress#start NPC, answer; returns (texts, menus)."""
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L)
    ids = [struct.unpack_from("<I", p, 2)[0] for pid, p in st.packets(3) if pid in (0x78, 0x7c)]
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    nid = 0
    for pid, p in st.packets(2):
        if pid == 0x95 and p[6:30].split(b"\0")[0].startswith(b"Sorceress"): nid = struct.unpack_from("<I", p, 2)[0]
    s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
    texts, menus = [], []
    for _ in range(6):
        for pid, p in st.packets(1.0):
            if pid == 0xb4: texts.append(p[8:].split(b"\0")[0].decode("cp1251"))
            if pid == 0xb7: menus.append(p[8:].split(b"\0")[0].decode("cp1251")); s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, choice))
            if pid == 0xb5: s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
            if pid == 0xb6: s.map_sock.sendall(struct.pack("<HI", 0x146, nid))
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(1)
    return texts, menus
def login(choice, **kw):
    """Map login with kw (pad8/pad13), answer the dialog with `choice`; returns (texts, menus)."""
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter(**kw)[0] == "ok"
    st = Stream(s.map_sock, L)
    texts, menus = [], []
    for _ in range(8):
        got = list(st.packets(1.0))
        for pid, p in got:
            nid = struct.unpack_from("<I", p, 4)[0] if pid in (0xb4, 0xb7) else 0
            if pid in (0xb5, 0xb6): nid = struct.unpack_from("<I", p, 2)[0]
            if pid == 0xb4: texts.append(p[8:].split(b"\0")[0].decode("cp1251"))
            if pid == 0xb7: menus.append(p[8:].split(b"\0")[0].decode("cp1251")); s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, choice))
            if pid == 0xb5: s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
            if pid == 0xb6: s.map_sock.sendall(struct.pack("<HI", 0x146, nid))
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(1)
    return texts, menus
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,1,1,40,40,10,10,'new_zone01',53,111,'new_zone01',53,111)" % (aid, N))
    srv("start"); time.sleep(10)
    t, m = login(2, pad8=2, pad13=BRK(3))
    check("1 BornRok uk: the question in English, Ukrainian marked, choice 2 -> #gl_lang 1",
          "Choose the language of NPC dialogs." in t and all(x.isascii() for x in t)
          and m[:1] == ["English:Ukrainian (client language):Russian:Close"] and reg("#gl_lang") == "1"
          and charreg("lang_asked") == "1", (t, m, reg("#gl_lang"), charreg("lang_asked")))
    t, m = login(4, pad8=2, pad13=BRK(3))
    check("2 the next login: no dialog", not m and not any("NPC" in x for x in t), (t, m))
    srv("stop"); reset_asked(); srv("start"); time.sleep(10)
    t, m = login(4, pad8=7, pad13=BRK(3))
    check("3 BornRok de: German named, no mark, Close keeps English",
          any("German" in x for x in t) and m[:1] == ["English:Ukrainian:Russian:Close"]
          and reg("#gl_lang") == "0" and reg("#gl_ru") == "0" and charreg("lang_asked") == "1", (t, m))
    srv("stop"); reset_asked(); srv("start"); time.sleep(10)
    t, m = login(3)
    check("4 the original client: no marks, choice 3 -> #gl_ru 1",
          m[:1] == ["English:Ukrainian:Russian:Close"] and not any("client" in x for x in t) and reg("#gl_ru") == "1"
          and t[-2:] == ["The language is Russian now.", "Goodbye!"], (t, m))
    srv("stop"); reset_asked(); sql("UPDATE `char` SET base_level=2 WHERE name='%s'" % N); srv("start"); time.sleep(10)
    t, m = login(4, pad8=2, pad13=BRK(3))
    check("5 a level 2 character is not asked", not m, (t, m))
    srv("stop"); aid = sql("SELECT account_id FROM login WHERE userid='%s'" % U)
    sql("REPLACE INTO global_reg_value (char_id,str,value,type,account_id) VALUES (0,'#lang','3',2,%s),(0,'#gl_ru','1',2,%s)" % (aid, aid))
    srv("start"); time.sleep(10)
    t, m = talk_sorceress(4)
    check("6 the Sorceress NPC, a Russian player: the plain menu in English, no first-login question",
          m[:1] == ["English:Ukrainian:Russian:Close"] and t[:3] == ["[Sorceress]", "Hello!", "Choose the language the world will speak to you in."]
          and not any("NPC dialogs" in x for x in t), (t, m))
    srv("stop"); reset_asked(); sql("UPDATE `char` SET base_level=1 WHERE name='%s'" % N); srv("start"); time.sleep(10)
    t, m = login(4, pad8=3, pad13=b"UOK\x02", pad2=1)
    out = open(os.path.join(run, "map.out"), "rb").read().decode("latin-1")
    check("7 uOK210 ru: Russian marked, logged as uOK210 r1",
          m[:1] == ["English:Ukrainian:Russian (client language):Close"] and "Client: 'uOK210 r1'" in out, (t, m))
finally:
    srv("stop"); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
