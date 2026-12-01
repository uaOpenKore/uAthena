#!/usr/bin/env python3
"""refine20_e2e.py <run dir>: the original refine stretched to +20 (S. 2026-12-01: the +99 system is gone).
A blacksmith (Hollengrhen, prt_in), a Knife (1201, weapon lv 1) at +9 and at +12, a Guard (2101, armor) at +0 and +20.
 0 refine.txt loads without script errors
 1 Knife +9 -> +10: safe to +7, then 60% falling evenly to 20% at +20 -> 53.34%, + DEX 13 (1 + job 12) = +1%, LUK 14
   (12 + job 2) = +1% -> 55.34%; 1 Oridecon, 50 zeny, no Bradium
 2 Knife +12 -> +13: 43.34% + 2% = 45.34%; also 1 Bradium
 3 without the Bradium: "You are short of" Bradium, nothing taken
 4 with it: one attempt takes exactly 1 Oridecon + 1 Bradium + 50 zeny; the Knife ends +13 (success) or is gone (1% of failures: +11)
 5 a WORN Guard +0: 100.00%, 1 Elunium; refined it stays worn at +1
 6 a +20 item is not offered (the end)
 8 no script errors in the map-server output during the dialogs (eAthena's && does not short-circuit: countitem(0))
 7 HD protection (HD Oridecon + HD Bradium instead of the plain ones): the Knife ends +13 or +9 (-3; 1% of failures +11), never gone"""
import os, re, struct, subprocess, sys, time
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
U, N, PW = "rf20t01", "Rf20T01", "rfpw01"

def enter():
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L); pk = list(st.packets(3))
    ids = set(struct.unpack_from("<I", p, 2)[0] for pid, p in pk if pid in (0x78, 0x7c))
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    names = {}
    for pid, p in st.packets(2):
        if pid == 0x95: names[struct.unpack_from("<I", p, 2)[0]] = p[6:30].split(b"\0")[0].decode("latin-1")
    smith = [i for i, n in names.items() if n.startswith("Hollengrhen")]
    return s, st, (smith[0] if smith else 0), names

def dialog(s, st, npc, pick):
    """walk the dialog; pick(menu_text) -> 1-based choice or 255 (cancel). -> (texts, menus seen)"""
    texts, menus = [], []
    s.map_sock.sendall(struct.pack("<HIB", 0x90, npc, 1))
    for _ in range(40):
        got = list(st.packets(1.2))
        texts += [p[8:].split(b"\0")[0].decode("cp1251", "replace") for pid, p in got if pid == 0xb4]
        mm = [p[8:].split(b"\0")[0].decode("cp1251", "replace") for pid, p in got if pid == 0xb7]
        menus += mm
        ids = [pid for pid, p in got]
        if 0xb6 in ids:
            s.map_sock.sendall(struct.pack("<HI", 0x146, npc)); list(st.packets(1)); break
        if mm:
            s.map_sock.sendall(struct.pack("<HIB", 0xb8, npc, pick(mm[-1], texts)))
        elif 0xb5 in ids:
            s.map_sock.sendall(struct.pack("<HI", 0xb9, npc))
        elif not got:
            break
    return texts, menus

def entry(menu, word):
    items = menu.split(":")
    for k, it in enumerate(items):
        if word in it: return k + 1
    return 255

def inv(cid, nameid):
    return sql("SELECT IFNULL(SUM(amount),0) FROM inventory WHERE char_id=%s AND nameid=%d" % (cid, nameid))

try:
    srv("stop")
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,zeny,str,agi,vit,`int`,dex,luk,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',10,99,50,100000,1,1,1,1,1,12,5000,5000,500,500,'prt_in',63,57,'prontera',150,150)" % (aid, N))
    cid = sql("SELECT char_id FROM `char` WHERE name='%s'" % N)
    sql("INSERT INTO inventory (char_id,nameid,amount,identify,refine,equip) VALUES (%s,1201,1,1,9,0),(%s,1201,1,1,12,0),(%s,2101,1,1,0,32),(%s,2101,1,1,20,0),(%s,984,5,1,0,0),(%s,985,5,1,0,0)" % ((cid,) * 6))
    m0 = os.path.getsize(os.path.join(run, "map.out"))
    srv("start"); time.sleep(8)
    out = open(os.path.join(run, "map.out"), errors="replace").read()[m0:]
    bad = [l for l in out.splitlines() if "refine.txt" in l]
    check("0 refine.txt loads without script errors", not bad, bad[:3])

    def look(item):
        s, st, smith, names = enter()
        def pick(menu, texts):
            if "Refine an item" in menu: return 1
            if item in menu: return entry(menu, item)
            if "Refine!" in menu: return entry(menu, "Cancel")
            return 255
        t, m = dialog(s, st, smith, pick)
        try: s.quit_game(wait=2)
        except Exception: pass
        time.sleep(2)
        return " | ".join(t), m
    t, m = look("+9 Knife")
    check("1 Knife +9: 55.34%, 1 Oridecon, 50 zeny, no Bradium", "+9 -> +10" in t and "55.34%" in t and "Needs: 1 Oridecon" in t
          and "50 Zeny" in t and "Bradium" not in t, t[-300:])
    t, m = look("+12 Knife")
    check("2 Knife +12: 45.34%, also 1 Bradium", "+12 -> +13" in t and "45.34%" in t and "Bradium" in t, t[-300:])
    check("6 a +20 Guard is not offered", not any("+20 Guard" in x for x in m), m[:2])

    def go(item):
        s, st, smith, names = enter()
        def pick(menu, texts):
            if "Refine an item" in menu: return 1
            if item in menu: return entry(menu, item)
            if "Refine!" in menu:
                pick.n += 1
                return entry(menu, "Refine!") if pick.n == 1 else entry(menu, "Cancel")
            if "Again" in menu: return entry(menu, "Enough")
            return 255
        pick.n = 0
        t, m = dialog(s, st, smith, pick)
        try: s.quit_game(wait=2)
        except Exception: pass
        time.sleep(2)
        return " | ".join(t)
    srv("stop"); srv("start"); time.sleep(8)
    t = go("+12 Knife")
    srv("stop")
    check("3 without the Bradium: short of Bradium, nothing taken", "short of" in t and "Bradium" in t and inv(cid, 984) == "5"
          and sql("SELECT COUNT(*) FROM inventory WHERE char_id=%s AND nameid=1201 AND refine=12" % cid) == "1", (t[-200:], inv(cid, 984)))
    sql("INSERT INTO inventory (char_id,nameid,amount,identify) VALUES (%s,6224,1,1)" % cid)
    z0 = int(sql("SELECT zeny FROM `char` WHERE char_id=%s" % cid))
    srv("start"); time.sleep(8)
    t = go("+12 Knife")
    srv("stop")
    z1 = int(sql("SELECT zeny FROM `char` WHERE char_id=%s" % cid))
    k13 = sql("SELECT COUNT(*) FROM inventory WHERE char_id=%s AND nameid=1201 AND refine=13" % cid)
    k12 = sql("SELECT COUNT(*) FROM inventory WHERE char_id=%s AND nameid=1201 AND refine=12" % cid)
    k11 = sql("SELECT COUNT(*) FROM inventory WHERE char_id=%s AND nameid=1201 AND refine=11" % cid)
    # 1% of the failures only drop 1 level
    ended = ("Success" in t and k13 == "1") or ("broke" in t and k13 == "0" and k12 == "0") or k11 == "1"
    check("4 one attempt: 1 Oridecon + 1 Bradium + 50 zeny; +13 or gone as said", inv(cid, 984) == "4" and inv(cid, 6224) == "0"
          and z0 - z1 == 50 and ended, (inv(cid, 984), inv(cid, 6224), z0, z1, k13, k12, t[-150:]))
    srv("start"); time.sleep(8)
    t = go("[E] +0 Guard")
    srv("stop")
    row = sql("SELECT refine, equip FROM inventory WHERE char_id=%s AND nameid=2101 AND refine<20" % cid).split()
    check("5 worn Guard +0: 100.00%, 1 Elunium; stays worn at +1", "100.00%" in t and "Needs: 1 Elunium" in t and row == ["1", "32"]
          and inv(cid, 985) == "4", (row, inv(cid, 985), t[-200:]))
    # 7: HD protection on the other Knife (+12 again if the first one broke, else the +13 / the +12 one)
    sql("DELETE FROM inventory WHERE char_id=%s AND nameid=1201" % cid)
    sql("INSERT INTO inventory (char_id,nameid,amount,identify,refine) VALUES (%s,1201,1,1,12),(%s,6240,1,1,0),(%s,6226,1,1,0)" % (cid, cid, cid))
    srv("start"); time.sleep(8)
    s, st, smith, names = enter()
    def pick_hd(menu, texts):
        if "Refine an item" in menu: return 1
        if "+12 Knife" in menu: return entry(menu, "+12 Knife")
        if "Refine!" in menu:
            pick_hd.n += 1
            if pick_hd.n == 1: return entry(menu, "HD protection")
            if pick_hd.n == 2: return entry(menu, "Refine!")
            return entry(menu, "Cancel")
        if "Again" in menu: return entry(menu, "Enough")
        return 255
    pick_hd.n = 0
    t, m = dialog(s, st, smith, pick_hd)
    t = " | ".join(t)
    try: s.quit_game(wait=2)
    except Exception: pass
    srv("stop")
    ref = sql("SELECT refine FROM inventory WHERE char_id=%s AND nameid=1201" % cid)
    check("7 HD protection: HD Oridecon + HD Bradium taken, the Knife ends +13 or +9, never gone",
          "loses 3 levels" in t and inv(cid, 6240) == "0" and inv(cid, 6226) == "0" and ref in ("13", "11", "9"), (ref, t[-250:]))
    out = open(os.path.join(run, "map.out"), errors="replace").read()[m0:]
    bad = [l for l in out.splitlines() if "wrong item ID" in l or "script error" in l.lower()]
    check("8 no script errors in the map-server output", not bad, bad[:3])
finally:
    srv("stop")
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
