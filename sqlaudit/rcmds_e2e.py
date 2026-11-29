#!/usr/bin/env python3
"""rcmds_e2e.py <run dir>: the rAthena script commands added for the Renewal quest ports (S. 2026-11-29).
A test NPC (loaded through conf/import/map_conf.txt "npc:" for this run only) runs them:
 0 OnInit, no player: F_InsertComma (npc/backport/re_quests/_quest_functions.txt), charat / substr / replacestr (case, count) / round / ceil / floor / getnpcid / vip_status /
   freeloop (a 30000-command loop the guard stops without it) - printed with debugmes, compared here
 1 a player talks to it: isbegin_quest before / after setquest / after completequest = 0 / 1 / 2
 2 npcskill "AL_BLESSING",10,0,0 and "AL_INCAGI",10,0,0 give the Blessing and Increase AGI icons;
   npcskill "AL_HEAL",10,99,80 heals (1848 by (80+99)/8*(4+8*10); the character comes in with 10 HP of 485)
 3 delequip 6 (shoes) deletes the worn Sandals; showscript sends the line over the player (0x8d/0x8e);
   close3 closes the dialog (0xb6)"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths, enter_map  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
def mapout(): return open(os.path.join(run, "map.out"), errors="replace").read()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths()
U, N, PW = "rcmd01", "Rcmd01", "rcpw01"
QUEST = 1000  # any quest id of db/quest_db.txt
NPC = r'''prontera,155,150,4	script	RcmdsTest	105,{
	mes "[t]";
	mes "q0=" + isbegin_quest(%(q)d);
	setquest %(q)d;
	mes "q1=" + isbegin_quest(%(q)d);
	completequest %(q)d;
	mes "q2=" + isbegin_quest(%(q)d);
	npcskill "AL_BLESSING",10,0,0;
	npcskill "AL_INCAGI",10,0,0;
	npcskill "AL_HEAL",10,99,80;
	set .@d, delequip(6);
	mes "del=" + .@d + " shoes=" + getequipid(6);
	showscript "rcmds says hi";
	next;
	close3;
OnInit:
	debugmes "RCMDS charat=" + charat("abcdef",2) + "|" + charat("abc",9) + "|";
	debugmes "RCMDS substr=" + substr("abcdef",1,3) + "|" + substr("abc",2,9) + "|";
	debugmes "RCMDS replacestr=" + replacestr("aXbxcX","x","-") + "|" + replacestr("aXbxcX","x","-",0) + "|" + replacestr("aaaa","a","bb",1,2) + "|";
	debugmes "RCMDS round=" + round(17,5) + "|" + ceil(17,5) + "|" + floor(17,5) + "|" + ceil(15,5) + "|";
	debugmes "RCMDS npcid=" + (getnpcid(0) > 0) + "|" + (getnpcid(0,"RcmdsTest") == getnpcid(0)) + "|" + getnpcid(0,"NoSuchNpcRc") + "|";
	debugmes "RCMDS vip=" + vip_status(1) + "|";
	debugmes "RCMDS comma=" + callfunc("F_InsertComma",1234567) + "|" + callfunc("F_InsertComma",999) + "|" + callfunc("F_InsertComma",1000) + "|";
	freeloop(1);
	for (set .@i, 0; .@i < 30000; set .@i, .@i + 1) set .@x, .@x + 1;
	freeloop(0);
	debugmes "RCMDS freeloop=" + .@x + "|" + freeloop() + "|";
	end;
}
''' % {"q": QUEST}
def lines(pk, pid_):
    return [p[8 if pid_ == 0xb4 else 4:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == pid_]
MC = os.path.join(run, "conf", "import", "map_conf.txt")
mc0 = open(MC).read()
try:
    srv("stop")
    open(os.path.join(run, "rcmds_test.txt"), "w").write(NPC)
    open(MC, "w").write(mc0 + "\nnpc: rcmds_test.txt\n")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',0,90,10,10,3000,50,50,'prontera',155,148,'prontera',155,148)" % (aid, N))
    cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % N))
    sql("DELETE FROM quest WHERE char_id=%d" % cid)
    sql("INSERT INTO inventory (char_id, nameid, amount, equip, identify) VALUES (%d, 2401, 1, 64, 1)" % cid)  # Sandals, worn (shoes 0x40)
    m0 = len(mapout()); srv("start"); time.sleep(8)
    out = mapout()[m0:]
    got = {}
    for l in out.splitlines():
        i = l.find("RCMDS ")
        if i >= 0:
            k, v = l[i + 6:].split("=", 1); got[k] = v.strip()
    want = {"charat": "c||", "substr": "bcd||", "replacestr": "aXb-cX|a-b-c-|bbbbaa|", "round": "15|20|15|15|",
            "npcid": "1|1|0|", "vip": "0|", "comma": "1,234,567|999|1,000|", "freeloop": "30000|0|"}
    bad = {k: (got.get(k), v) for k, v in want.items() if got.get(k) != v}
    check("0 OnInit: charat/substr/replacestr/round/ceil/floor/getnpcid/vip_status/freeloop", not bad and "infinity loop" not in out, (bad, [l for l in out.splitlines() if "rcmds_test" in l or "infinity" in l][:3]))
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, L); pk = list(st.packets(2))
    ids = set(struct.unpack_from("<I", p, 2)[0] for pid, p in pk if pid in (0x78, 0x7c))
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    names = {struct.unpack_from("<I", p, 2)[0]: p[6:30].split(b"\0")[0].decode("latin-1") for pid, p in st.packets(1.5) if pid == 0x95}
    npc = next((i for i, n in names.items() if n.startswith("RcmdsTest")), None)
    s.map_sock.sendall(struct.pack("<HIB", 0x90, npc or 0, 1)); pk = list(st.packets(2.5))
    mes = lines(pk, 0xb4)
    check("1 isbegin_quest 0 / 1 / 2", "q0=0" in mes and "q1=1" in mes and "q2=2" in mes, mes)
    icons = set(struct.unpack_from("<H", p, 2)[0] for pid, p in pk if pid == 0x196 and p[8] == 1)
    hp = [struct.unpack_from("<i", p, 4)[0] for pid, p in pk if pid == 0xb0 and struct.unpack_from("<H", p, 2)[0] == 5]
    check("2 npcskill: Blessing + Increase AGI icons, Heal fills the HP", {10, 12} <= icons and hp and max(hp) >= 485, (icons, hp))
    over = [p for pid, p in pk if pid in (0x8d, 0x8e) and b"rcmds says hi" in p]
    check("3a delequip 6: the Sandals are gone (getequipid 6 = -1)", "del=1 shoes=-1" in mes, mes)
    check("3b showscript: the line over the player", bool(over), [hex(p) for p, _ in pk][:20])
    s.map_sock.sendall(struct.pack("<HI", 0xb9, npc or 0)); pk = list(st.packets(1.5))
    check("3c close3 closes the dialog", any(pid == 0xb6 for pid, p in pk), [hex(p) for p, _ in pk][:10])
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(1); srv("stop")
    check("3d the Sandals are deleted in the DB after the save", sql("SELECT COUNT(*) FROM inventory WHERE char_id=%d AND nameid=2401" % cid) == "0")
finally:
    srv("stop")
    open(MC, "w").write(mc0)
    try: os.remove(os.path.join(run, "rcmds_test.txt"))
    except OSError: pass
    sql("DELETE FROM quest WHERE char_id IN (SELECT char_id FROM `char` WHERE name='%s')" % N)
    sql("DELETE FROM inventory WHERE char_id IN (SELECT char_id FROM `char` WHERE name='%s')" % N)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
