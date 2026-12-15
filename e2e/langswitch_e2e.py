#!/usr/bin/env python3
"""langswitch_e2e.py <run dir>: at login, if the client's UI language differs from the NPC dialog language and the
NPCs have that language, the player is offered to switch to it or cancel (S. 2026-12-15).
 1 NPCs English, BornRok in Russian: "Switch to Russian" / "Cancel"; switch -> #lang 3
 2 next login, same client language: no offer
 3 NPCs Russian, BornRok in Ukrainian: offered; Cancel keeps Russian
 4 next login, Ukrainian again: not offered again (the refusal is kept for that client language)
 5 BornRok in German (no German NPC dictionary): no offer
 6 the original client (sends no language): no offer
 7 a new level-1 Novice: only the first-login language question, not this offer too"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub  # noqa: E402
sys.path.insert(0, SCR + "/e2e/tools")
from elemark_e2e import Stream, load_lengths  # noqa: E402
SP = SCR + "/e2e/tools"
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-uragnarok", "-pragnarok", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run(["bash", os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
U, N, PW = "langsw1", "LangSw1", "lswpw01"
BRK = b"BRK\x03"
def clean():
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def reg(name):
    return sql("SELECT r.value FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s' AND r.str='%s' AND r.char_id=0" % (U, name)) or "0"
def setreg(name, v):
    aid = sql("SELECT account_id FROM login WHERE userid='%s'" % U)
    sql("REPLACE INTO global_reg_value (char_id,str,value,type,account_id) VALUES (0,'%s','%s',2,%s)" % (name, v, aid))
def login(choice, **kw):
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter(**kw)[0] == "ok"
    st = Stream(s.map_sock, L)
    texts, menus = [], []
    for _ in range(7):
        for pid, p in st.packets(1.0):
            nid = struct.unpack_from("<I", p, 4)[0] if pid in (0xb4, 0xb7) else 0
            if pid in (0xb5, 0xb6): nid = struct.unpack_from("<I", p, 2)[0]
            if pid == 0xb4: texts.append(p[8:].split(b"\0")[0].decode("cp1251", "replace"))
            if pid == 0xb7: menus.append(p[8:].split(b"\0")[0].decode("cp1251", "replace")); s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, choice))
            if pid == 0xb5: s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
            if pid == 0xb6: s.map_sock.sendall(struct.pack("<HI", 0x146, nid))
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(1)
    return texts, menus
def restart(): srv("stop"); time.sleep(1)
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',1,20,10,400,400,50,50,'prontera',150,190,'prontera',150,190)" % (aid, N))
    srv("start"); time.sleep(8)
    t, m = login(1, pad8=3, pad13=BRK)
    srv("stop")
    check("1 EN NPCs, ru client: offered, switch -> #lang 3", m[:1] == ["Switch to Russian:Cancel"] and reg("#lang") == "3", (t, m, reg("#lang")))
    srv("start"); time.sleep(8)
    t, m = login(2, pad8=3, pad13=BRK)
    check("2 same client language next login: no offer", not m, (t, m))
    t, m = login(2, pad8=2, pad13=BRK)
    srv("stop")
    check("3 ru NPCs, uk client: offered, Cancel keeps Russian", m[:1] == ["Switch to Ukrainian:Cancel"] and reg("#lang") == "3", (t, m, reg("#lang")))
    srv("start"); time.sleep(8)
    t, m = login(1, pad8=2, pad13=BRK)
    check("4 uk client again after Cancel: not offered", not m, (t, m))
    t, m = login(1, pad8=7, pad13=BRK)
    check("5 de client (no German NPC dictionary): no offer", not m, (t, m))
    t, m = login(1)
    check("6 the original client: no offer", not m, (t, m))
    srv("stop")
    sql("UPDATE `char` SET class=0, base_level=1 WHERE name='%s'" % N)
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s'" % U)
    srv("start"); time.sleep(8)
    t, m = login(4, pad8=3, pad13=BRK)
    check("7 new level-1 Novice: only the first-login question", len(m) == 1 and "Switch" not in m[0]
          and "Choose the language of NPC dialogs." in t, (t, m))
finally:
    srv("stop"); clean()
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
