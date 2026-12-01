#!/usr/bin/env python3
"""refine2_e2e.py <run dir>: the new refine system at the blacksmith (S. 2026-11-30).
A Knife (1201, weapon lv 1) +49 in the bag, STR/DEX/INT/LUK 99, Hollengrhen in prt_in.
 0 refine.txt loads without script errors
 1 the bag item is listed ("+49 Knife") and its next level +50 shows: chance 66.52% (the stat cap at +50,
   (50 + 99/14) x (1 + 99/120) is above it), random break 0.10% (STR 99 -> the 0.1% floor)
 2 HD Oridecon on: the cap is 90% -> 90.00%; Bradium on: protection 34% + LUK/18 (LUK 99 + the job bonus: >= 39.50%)
 3 without the materials: "You are short of" Oridecon ..., nothing taken
 4 with them: the attempt takes exactly 50 Oridecon + 3 Steel + 1 Star Crumb + 2 Star Dust + 3 Bradium (+41..+60) and 50 zeny,
   and the item ends as the message says: +50 (success), +49 (protected), +46 (failure: -3) or gone (random break)
 5 armor the original way (S. 2026-12-01): a +0 Guard (2101, in the bag) shows 100.00%, 1 Elunium, no random break
 6 a WORN +0 Guard (listed with [E]) refined to +1: it stays worn (+1), took 1 Elunium + 2000 zeny and nothing else
 7 a +10 Guard is not offered any more (armor stops at +10)"""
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
U, N, PW = "rfn2t01", "Rfn2T01", "rfpw01"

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
        "VALUES (%d,0,'%s',10,99,50,100000,99,1,1,99,99,99,5000,5000,500,500,'prt_in',63,57,'prontera',150,150)" % (aid, N))
    cid = sql("SELECT char_id FROM `char` WHERE name='%s'" % N)
    sql("INSERT INTO inventory (char_id,nameid,amount,identify,refine) VALUES (%s,1201,1,1,49),(%s,2101,1,1,0)" % (cid, cid))
    m0 = os.path.getsize(os.path.join(run, "map.out"))
    srv("start"); time.sleep(8)
    out = open(os.path.join(run, "map.out"), errors="replace").read()[m0:]
    bad = [l for l in out.splitlines() if "refine.txt" in l]
    check("0 refine.txt loads without script errors", not bad, bad[:3])

    s, st, smith, names = enter()
    state = {"step": 0}
    def pick_info(menu, texts):
        # main menu -> 1 (refine); item list -> the Knife; options -> Cancel
        if "Refine an item" in menu: return 1
        if "Knife" in menu: return entry(menu, "Knife")
        if "Refine!" in menu: return entry(menu, "Cancel")
        return 255
    texts, menus = dialog(s, st, smith, pick_info)
    allt = " | ".join(texts)
    check("1 '+49 Knife' listed; +50: chance 66.52%, random break 0.10%",
          any("+49 Knife" in m for m in menus) and "+49 -> +50" in allt and "66.52%" in allt and "0.10%" in allt, (menus[:2], texts[-8:]))
    seq = iter([])
    def pick_toggle(menu, texts):
        if "Refine an item" in menu: return 1
        if "Knife" in menu: return entry(menu, "Knife")
        if "Refine!" in menu:
            pick_toggle.n += 1
            if pick_toggle.n == 1: return entry(menu, "chance x2")   # HD Oridecon on
            if pick_toggle.n == 2: return entry(menu, "protection")  # Bradium on
            if pick_toggle.n == 3: return entry(menu, "Refine!")     # short of materials
            return entry(menu, "Cancel")
        return 255
    pick_toggle.n = 0
    z0 = int(sql("SELECT zeny FROM `char` WHERE char_id=%s" % cid))
    texts, menus = dialog(s, st, smith, pick_toggle)
    allt = " | ".join(texts)
    pm = re.search(r"Protection on failure: (\d+)\.(\d\d)%", allt)
    check("2 HD Oridecon on -> 90.00%; Bradium on -> protection 34% + LUK/18 (>= 39.50%)",
          "90.00%" in allt and pm is not None and int(pm.group(1)) * 100 + int(pm.group(2)) >= 3950, texts[-14:])
    check("3 without the materials: 'You are short of' Oridecon, nothing taken", "You are short of" in allt and "Oridecon" in allt, texts[-4:])
    try: s.quit_game(wait=2)
    except Exception: pass
    srv("stop")
    check("3b nothing taken: the Knife still +49", sql("SELECT refine FROM inventory WHERE char_id=%s AND nameid=1201" % cid) == "49")
    z0 = int(sql("SELECT zeny FROM `char` WHERE char_id=%s" % cid))  # the stand's first login bumps zeny: take it now
    # the materials: Oridecon 60, Steel 5, Star Crumb 2, Star Dust 4, Bradium 3
    for nid, amt in ((984, 60), (999, 5), (1000, 2), (1001, 4), (6224, 3)):
        sql("INSERT INTO inventory (char_id,nameid,amount,identify) VALUES (%s,%d,%d,1)" % (cid, nid, amt))
    srv("start"); time.sleep(8)
    s, st, smith, names = enter()
    def pick_go(menu, texts):
        if "Refine an item" in menu: return 1
        if "Knife" in menu: return entry(menu, "Knife")
        if "Refine!" in menu:
            pick_go.n += 1
            if pick_go.n == 1: return entry(menu, "protection")  # Bradium on
            if pick_go.n == 2: return entry(menu, "Refine!")
            return entry(menu, "Cancel")
        if "Again" in menu: return entry(menu, "Enough")
        return 255
    pick_go.n = 0
    texts, menus = dialog(s, st, smith, pick_go)
    allt = " | ".join(texts)
    try: s.quit_game(wait=2)
    except Exception: pass
    srv("stop")
    ref = sql("SELECT IFNULL(MAX(refine),-1) FROM inventory WHERE char_id=%s AND nameid=1201" % cid)
    used = (inv(cid, 984), inv(cid, 999), inv(cid, 1000), inv(cid, 1001), inv(cid, 6224))
    zeny = int(sql("SELECT zeny FROM `char` WHERE char_id=%s" % cid))
    expect = ("Success" in allt and ref == "50") or ("protection held" in allt and ref == "49") or \
             ("dropped to +46" in allt and ref == "46") or ("broke by bad luck" in allt and ref == "-1")
    check("4 the attempt takes 50 Ori + 3 Steel + 1 Crumb + 2 Dust + 3 Bradium + 50 z; the item ends as said",
          used == ("10", "2", "1", "2", "0") and zeny == z0 - 50 and expect, (used, zeny, z0, ref, texts[-3:]))
    srv("start"); time.sleep(8)
    s, st, smith, names = enter()
    def pick_guard(menu, texts):
        if "Refine an item" in menu: return 1
        if "Guard" in menu: return entry(menu, "Guard")
        if "Refine!" in menu: return entry(menu, "Cancel")
        return 255
    texts, menus = dialog(s, st, smith, pick_guard)
    allt = " | ".join(texts)
    check("5 a +0 Guard: 100.00%, 1 Elunium, no random break", "+0 -> +1" in allt and "100.00%" in allt and
          "Needs: 1 Elunium" in allt and "random break" not in allt, texts[-8:])
    try: s.quit_game(wait=2)
    except Exception: pass
    srv("stop")
    sql("UPDATE inventory SET equip=32 WHERE char_id=%s AND nameid=2101" % cid)  # worn on the left hand (shield)
    for nid, amt in ((985, 1), (919, 10), (998, 5), (6223, 1)):
        sql("INSERT INTO inventory (char_id,nameid,amount,identify) VALUES (%s,%d,%d,1)" % (cid, nid, amt))
    srv("start"); time.sleep(8)
    s, st, smith, names = enter()
    def pick_worn(menu, texts):
        if "Refine an item" in menu: return 1
        if "[E] +0 Guard" in menu: return entry(menu, "[E] +0 Guard")
        if "Refine!" in menu:
            pick_worn.n += 1
            if pick_worn.n == 1: return entry(menu, "Refine!")
            return entry(menu, "Cancel")
        if "Again" in menu: return entry(menu, "Enough")
        return 255
    pick_worn.n = 0
    texts, menus = dialog(s, st, smith, pick_worn)
    allt = " | ".join(texts)
    try: s.quit_game(wait=2)
    except Exception: pass
    srv("stop")
    row = sql("SELECT refine, equip FROM inventory WHERE char_id=%s AND nameid=2101" % cid).split()
    left = (inv(cid, 985), inv(cid, 919), inv(cid, 998), inv(cid, 6223))
    check("6 a worn +0 Guard ([E]) refined: +1 and still worn; 1 Elunium taken, Animal Skin / Iron / Carnium not",
          any("[E] +0 Guard" in m for m in menus) and "Success" in allt and row == ["1", "32"] and
          left == ("0", "10", "5", "1"), (row, left, texts[-2:]))
    sql("UPDATE inventory SET refine=10 WHERE char_id=%s AND nameid=2101" % cid)
    srv("start"); time.sleep(8)
    s, st, smith, names = enter()
    texts, menus = dialog(s, st, smith, pick_guard)
    try: s.quit_game(wait=2)
    except Exception: pass
    srv("stop")
    check("7 a +10 Guard is not offered any more", not any("Guard" in m for m in menus), menus[:3])
finally:
    srv("stop")
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
