#!/usr/bin/env python3
"""eclrecall_e2e.py <run dir>: Fairy Wing (2916) gives Return To Eclage (skill 1020, rAthena ECLAGE_RECALL; S. 14.12).
 0 worn by a level 90: skill 1020 lv 1 shows up in the skill list
 1 using it (3 s cast) moves the char to ecl_in01 47,31
 2 used again at once: refused (5 min reuse)"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/e2e/tools")
import rostub  # noqa: E402
from elemark_e2e import Stream, load_lengths, use_skill  # noqa: E402
SP = SCR + "/e2e/tools"
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-uragnarok", "-pragnarok", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run(["bash", os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
U, N, PW = "eclr01", "Eclr01", "ecpw01"

def cleanup():
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)

def skills(p):  # 0x10f: id(2) inf(4) lv(2) sp(2) range(2) name(24) up(1) = 37
    return {struct.unpack_from("<H", p, o)[0]: struct.unpack_from("<H", p, o + 6)[0] for o in range(4, len(p) - 36, 37)}

try:
    srv("stop"); cleanup()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',7,90,50,1000,5000,5000,500,500,'prontera',150,190,'prontera',150,190)" % (aid, N))
    cid = sql("SELECT char_id FROM `char` WHERE name='%s'" % N)
    sql("INSERT INTO inventory (char_id, nameid, amount, identify, equip) VALUES (%s, 2916, 1, 1, 136)" % cid)
    srv("start"); time.sleep(8)
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L); sk = {}
    for pid, p in st.packets(3):
        if pid == 0x10f: sk = skills(p)
    check("0 Fairy Wing worn: skill 1020 lv 1 in the list", sk.get(1020) == 1, sorted(sk)[-5:])
    use_skill(s.map_sock, 1020, aid)
    moved, seen = None, []
    for pid, p in st.packets(6):
        seen.append(hex(pid))
        if pid == 0x13e and struct.unpack_from("<H", p, 10)[0] == 1020: seen.append("cast")
        if pid == 0x91: moved = (p[2:18].split(b"\0")[0].decode(), struct.unpack_from("<HH", p, 18))
    check("1 moved to ecl_in01 47,31", moved == ("ecl_in01.gat", (47, 31)), (moved, seen[:20]))
    if moved: s.map_sock.sendall(struct.pack("<H", 0x7D)); list(st.packets(2))
    use_skill(s.map_sock, 1020, aid)
    again, fail = None, False
    for pid, p in st.packets(5):
        if pid == 0x91: again = p[2:18].split(b"\0")[0]
        if pid == 0x13e and struct.unpack_from("<H", p, 10)[0] == 1020: fail = True  # a cast bar = not blocked
    check("2 again at once: refused (no cast, no move)", again is None and not fail, (again, fail))
    try: s.quit_game(wait=2)
    except Exception: pass
finally:
    srv("stop"); cleanup()
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
