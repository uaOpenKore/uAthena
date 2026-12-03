#!/usr/bin/env python3
"""brk_iteminfo_e2e.py <run dir>: the server describes items the GRF lacks to BornRok (0x7b00, db/client_iteminfo.txt;
S. 2026-12-02: the old client shows them as unknown, BornRok gets the info from the server).
 1 BornRok 0.0.172 (BRK mark, build 172 in bytes 2-3): 0x7b00 arrives with every line of client_iteminfo.txt
   (the 216 enchant stones), e.g. 8000 "Ench STR +1" with its description
 2 the next session gets it again (once per connection)
 3 BornRok 0.0.171 and the original client: no 0x7b00 (they could not frame it)"""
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
U, N, PW = "brkii1", "BrkItemInfo1", "bipw01"
want = [l for l in open(os.path.join(run, "db", "client_iteminfo.txt"), encoding="latin-1") if l[:1].isdigit()]
def clean():
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def entries(**kw):
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter(**kw)[0] == "ok"
    st = Stream(s.map_sock, L)
    out = {}
    for pid, p in st.packets(4):
        if pid != 0x7b00: continue
        cnt, o = struct.unpack_from("<H", p, 4)[0], 6
        for _ in range(cnt):
            iid, nl = struct.unpack_from("<HB", p, o); name = p[o + 3:o + 3 + nl].decode("latin-1")
            dl = struct.unpack_from("<H", p, o + 3 + nl)[0]; desc = p[o + 5 + nl:o + 5 + nl + dl].decode("latin-1")
            out[iid] = (name, desc); o += 5 + nl + dl
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(1)
    return out
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,last_map,last_x,last_y,save_map,save_x,save_y) VALUES (%d,0,'%s','prontera',150,150,'prontera',150,150)" % (aid, N))
    srv("start"); time.sleep(7)
    entries()  # warm-up: the first login's own dialogs
    e = entries(pad13=b"BRK\x00", pad2=172)
    check("1 BornRok 0.0.172: all %d lines, 8000 = Ench STR +1 with its description" % len(want),
          len(e) == len(want) and e.get(8000, ("",))[0] == "Ench STR +1" and "Enchanter" in e.get(8000, ("", ""))[1], (len(e), e.get(8000)))
    e2 = entries(pad13=b"BRK\x00", pad2=172)
    check("2 the next session gets it again", len(e2) == len(want), len(e2))
    check("3 BornRok 0.0.171: none", not entries(pad13=b"BRK\x00", pad2=171))
    check("3 the original client: none", not entries())
finally:
    srv("stop"); clean()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
