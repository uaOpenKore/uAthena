#!/usr/bin/env python3
"""thorn_e2e.py <run dir>: Blacksmith Thorn (Eden, moc_para01 111,83) hands out the 70-79 weapon (reports 13-14.12).
13.12: the weapon menu loop compared item ids with a "\\x7F" string -> op_2 C_NE stopped the script;
14.12: 10 of the weapons were missing from the item db -> armor given, weapon not.
 0 a Crusader with para_2nd02 1 picks Eden Spear I: gets 1434 and the armor (15031); para_2nd02 2, eden70_wpn 1
 1 a Crusader who got the armor but no weapon (para_2nd02 2, eden70_wpn 0): Thorn gives it now (Eden Slayer III)
 2 talking again does not give a second weapon"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/e2e/tools")
import rostub  # noqa: E402
from elemark_e2e import Stream, chat, load_lengths  # noqa: E402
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
U, N, PW = "thorn01", "Thorn01", "thpw01"

def cleanup():
    sql("DELETE r FROM global_reg_value r JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)

def reg(cid, k): return sql("SELECT value FROM global_reg_value WHERE char_id=%s AND str='%s'" % (cid, k)) or "0"

def talk(menus):
    """Click Thorn and walk the dialog: next on 0xb5, the given menu choices on 0xb7, close on 0xb6.
    Returns (item ids received, all dialog text)."""
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    sock = s.map_sock; st = Stream(sock, L)
    npc = None
    for pid, p in st.packets(4):
        if pid == 0x78 and len(p) >= 49:
            x = (p[46] << 2) | (p[47] >> 6); y = ((p[47] & 0x3F) << 4) | (p[48] >> 4)
            if (x, y) == (111, 83): npc = struct.unpack_from('<I', p, 2)[0]
    got, text, menus = [], [], list(menus)
    if npc:
        sock.sendall(struct.pack('<HIB', 0x90, npc, 1))
        for _ in range(40):
            moved = False
            for pid, p in st.packets(1.5):
                moved = True
                if pid == 0xB4: text.append(p[8:].split(b'\0')[0].decode('latin-1'))
                elif pid == 0xB5: sock.sendall(struct.pack('<HI', 0xB9, npc))
                elif pid == 0xB7:
                    text.append('MENU ' + p[8:].split(b'\0')[0].decode('latin-1'))
                    sock.sendall(struct.pack('<HIB', 0xB8, npc, menus.pop(0) if menus else 255))
                elif pid == 0xB6: sock.sendall(struct.pack('<HI', 0x146, npc))
                elif pid in (0xA0, 0x2D4) and p[-1] == 0: got.append(struct.unpack_from("<H", p, 6)[0])
            if not moved: break
    try: s.quit_game(wait=2)
    except Exception: pass
    return got, text, npc

try:
    srv("stop"); cleanup()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',14,75,50,1000,5000,5000,500,500,'moc_para01',111,80,'moc_para01',111,80)" % (aid, N))
    cid = sql("SELECT char_id FROM `char` WHERE name='%s'" % N)
    sql("INSERT INTO inventory (char_id, nameid, amount, identify) VALUES (%s, 6219, 1, 1)" % cid)  # Eden Group Mark
    sql("INSERT INTO global_reg_value (char_id,str,value,type,account_id) VALUES (%s,'para_2nd02','1',3,0)" % cid)
    srv("start"); time.sleep(8)
    got, text, npc = talk([3, 2, 3])  # Give me new equipment -> I have free space -> Eden Group Spear I
    check("0 Thorn found", npc is not None)
    check("0 a Crusader picks Eden Spear I: gets 1434 + armor 15031", 1434 in got and 15031 in got, (got, text[-6:]))
    for _ in range(30):  # the logout save reaches the DB a little later
        if (reg(cid, "para_2nd02"), reg(cid, "eden70_wpn")) == ("2", "1"): break
        time.sleep(1)
    check("0 para_2nd02 2, eden70_wpn 1", (reg(cid, "para_2nd02"), reg(cid, "eden70_wpn")) == ("2", "1"),
          (reg(cid, "para_2nd02"), reg(cid, "eden70_wpn")))
    # the 14.12 victims: armor done (para_2nd02 2), no weapon, no flag
    srv("stop")
    sql("DELETE i FROM inventory i WHERE char_id=%s AND nameid<>6219" % cid)
    sql("DELETE FROM global_reg_value WHERE char_id=%s AND str='eden70_wpn'" % cid)
    srv("start"); time.sleep(8)
    got, text, _ = talk([3, 1])  # Give me new equipment -> (owed weapon) Eden Group Slayer III
    check("1 the owed weapon now: Eden Slayer III", got == [1197], (got, text[-6:]))
    got, text, _ = talk([3])
    check("2 no second weapon", got == [], (got, text[-4:]))
finally:
    srv("stop"); cleanup()
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
