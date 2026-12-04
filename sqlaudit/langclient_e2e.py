#!/usr/bin/env python3
"""langclient_e2e.py <run dir>: which NPC dialog languages a client is offered (S. 2026-12-02: "uaRO.exe can do the
Cyrillic languages, Belarusian and others; the other languages only BornRok"). The server loads db/lang_<code>.txt for
every language of the fixed list; a cp1251 language (uk ru be bg mk sr) is for every client, the others (UTF-8) only
for a BornRok that announces UTF-8 NPC text (BRK capability bit 2). The test writes two throwaway dictionaries:
lang_be.txt (cp1251) and lang_de.txt (UTF-8), and removes them at the end.
 The Sorceress herself talks English only (S. 2026-12-03, nolang); a plain test NPC (npc_test/langprobe.txt) shows the
 translation.
 1 the original client: the Sorceress offers English, Ukrainian, Russian and Belarusian, not German
 2 choosing Belarusian: #lang 32, the legacy #gl_lang / #gl_ru 0, and the next dialog is in Belarusian; the Sorceress
   still says "Hello!"
 3 BornRok with UTF-8 (BRK bit 2): German is offered too; choosing it sets #lang 7 and the dialog is in German (UTF-8),
   the translation starting with the UTF-8 BOM (BornRok reads that text as UTF-8, all other server text as cp1251);
   a cp1251 translation (Belarusian) has no BOM
 4 the same account on the original client: German cannot be shown there, so the dialog stays English
 5 choosing Ukrainian: #lang 2 and the legacy #gl_lang 1 (the scripts' own Ukrainian branches)
 6 Uzbek (S. 2026-12-03, one of ms fil sw uz added in plain Latin = cp1251): offered on the original client, #lang 38,
   the dialog is in Uzbek"""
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
U, N, PW = "langc1", "LangClient1", "lcpw01"
DICTS = {os.path.join(run, "db", "lang_be.txt"): "Hello!\tПрывітанне!\n".encode("cp1251"),
         os.path.join(run, "db", "lang_de.txt"): "Hello!\tHallo, Grüße!\n".encode("utf-8"),
         os.path.join(run, "db", "lang_uz.txt"): "Hello!\tSalom, do'stim!\n".encode("cp1251")}
def clean():
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s'" % U)
    sql("DELETE r FROM global_reg_value r JOIN `char` c USING(char_id) JOIN login l ON c.account_id=l.account_id WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def reg(name):
    return sql("SELECT r.value FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s' AND r.str='%s'" % (U, name)) or "0"
def talk(choice, npc=b"Sorceress", **kw):
    """Login, click the NPC (Sorceress#start), answer the menu with `choice`; returns (raw texts, menus)."""
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter(**kw)[0] == "ok"
    st = Stream(s.map_sock, L)
    ids = [struct.unpack_from("<I", p, 2)[0] for pid, p in st.packets(3) if pid in (0x78, 0x7c)]
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    nid = 0
    for pid, p in st.packets(2):
        if pid == 0x95 and p[6:30].split(b"\0")[0].startswith(npc): nid = struct.unpack_from("<I", p, 2)[0]
    s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
    texts, menus = [], []
    try:
        for _ in range(6):
            for pid, p in st.packets(1.0):
                if pid == 0xb4: texts.append(p[8:].split(b"\0")[0])
                if pid == 0xb7: menus.append(p[8:].split(b"\0")[0].decode("cp1251", "replace")); s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, choice))
                if pid == 0xb5: s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
                if pid == 0xb6: s.map_sock.sendall(struct.pack("<HI", 0x146, nid))
    except ConnectionError:
        pass  # e.g. a choice past the end of the menu
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(1)
    return texts, menus
BRK_UTF8 = dict(pad8=7, pad13=b"BRK\x07")  # German UI, capabilities: renewal sprites + language + UTF-8 NPC text
try:
    srv("stop"); clean()
    for p, b in DICTS.items(): open(p, "wb").write(b)
    subprocess.run(["cp", os.path.join(SP, "npc_test", "langprobe.txt"), os.path.join(run, "e2e_npc", "langprobe.txt")])
    MC = os.path.join(run, "conf", "import", "map_conf.txt")
    if "langprobe.txt" not in open(MC).read():
        open(MC, "a").write("npc: e2e_npc/langprobe.txt\n")
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,5,1,40,40,10,10,'new_zone01',60,111,'new_zone01',60,111)" % (aid, N))
    srv("start"); time.sleep(15)
    t, m = talk(4)
    check("1 original client: English/Ukrainian/Russian/Belarusian, no German",
          m[:1] == ["English:Ukrainian:Russian:Belarusian:Uzbek:Close"], (t, m))
    check("2 Belarusian chosen: #lang 32, legacy regs 0", reg("#lang") == "32" and reg("#gl_lang") == "0" and reg("#gl_ru") == "0",
          (reg("#lang"), reg("#gl_lang"), reg("#gl_ru")))
    t, m = talk(1, npc=b"LangProbe")
    check("2 the next dialog is in Belarusian", "Прывітанне!".encode("cp1251") in t, t)
    check("3 a cp1251 translation has no UTF-8 BOM", not any(b"\xef\xbb\xbf" in x for x in t), t)
    t, m = talk(6)  # Close
    check("2 the Sorceress still talks English", b"Hello!" in t and "Прывітанне!".encode("cp1251") not in t, t)
    t, m = talk(4, **BRK_UTF8)  # the menu is in list order: German (7) before Belarusian (32)
    check("3 BornRok with UTF-8: German offered", m[:1] == ["English:Ukrainian:Russian:German (client language):Belarusian:Uzbek:Close"], m)
    check("3 German chosen: #lang 7", reg("#lang") == "7", reg("#lang"))
    t, m = talk(1, npc=b"LangProbe", **BRK_UTF8)
    check("3 the dialog is in German, UTF-8", b"\xef\xbb\xbf" + "Hallo, Grüße!".encode("utf-8") in t, t)
    t, m = talk(1, npc=b"LangProbe")
    check("4 the original client: German can't be shown, the dialog stays English", b"Hello!" in t, (t, m))
    t, m = talk(2)
    check("5 Ukrainian chosen: #lang 2, #gl_lang 1", reg("#lang") == "2" and reg("#gl_lang") == "1" and reg("#gl_ru") == "0",
          (reg("#lang"), reg("#gl_lang"), reg("#gl_ru")))
    t, m = talk(5)  # English Ukrainian Russian Belarusian Uzbek
    check("6 Uzbek offered on the original client and chosen: #lang 38", reg("#lang") == "38", (reg("#lang"), m))
    t, m = talk(1, npc=b"LangProbe")
    check("6 the dialog is in Uzbek", b"Salom, do'stim!" in t, t)
finally:
    srv("stop"); clean()
    for p in DICTS:
        try: os.remove(p)
        except OSError: pass
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
