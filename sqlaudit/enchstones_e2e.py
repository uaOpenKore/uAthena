#!/usr/bin/env python3
"""enchstones_e2e.py <run dir>: enchant stones handed out by the loaded backport enchant NPCs exist (S. 2026-12-02).
The Malangdo / Mora / Illusion / Upgrade / Edda enchanters put stone ids into the last card slot, but 83 of those
stones were missing from db/item_db.txt, so the enchant gave no bonus and the client saw an unknown item.
 1 every enchant stone id (rAthena item_db SubType Enchant) in the live code of the loaded enchant NPCs is in db/item_db.txt
 2 the map-server loads without item script errors for the added stones
 3 a stone in the last card slot of worn armor gives its bonus: Fighting_Spirit4 (4808) = ATK +15, HIT +5.
   status_calc_pc ran card scripts only up to the item's own slot count, so a stone above it never applied.
 4 card removal (successremovecards, getequipcardcnt) takes the real cards only: a stone above the item's own
   slots stays on the item and is not handed out (it used to come back as an item that fits any armor slot)."""
import os, re, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "lib"))
import rostub  # noqa: E402,F401
import radb  # noqa: E402
from e2elib import Stream, load_lengths, enter_map  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
WT = os.path.realpath(os.path.join(run, "db", ".."))
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c

# 1 static coverage
ra = radb.load(SCR + "/ra_full/rathena/db/re")
ours = set()
for l in open(os.path.join(run, "db", "item_db.txt"), encoding="latin-1"):
    p = l.split(",")
    if p[0].strip().isdigit(): ours.add(int(p[0]))
conf = open(os.path.join(run, "npc", "scripts_athena.conf"), encoding="latin-1").read()
loaded = re.findall(r"^npc: (npc/backport/re_merchants/enchan_[^\s]+\.txt)", conf, re.M)
missing = {}
for f in loaded:
    s = open(os.path.join(run, f), encoding="latin-1").read()
    live = re.sub(r"//.*", "", "\n".join(l for l in s.split("\n") if not l.lstrip().startswith("//")))
    for n in set(int(x) for x in re.findall(r"\b\d{4,5}\b", live)):
        if n in ra and ra[n].get("subtype") == "Enchant" and n not in ours: missing.setdefault(f.split("/")[-1], []).append(n)
check("all enchant stones of %d loaded enchant NPCs are in item_db" % len(loaded), not missing,
      {k: len(v) for k, v in missing.items()})

U, N, PW = "ench01", "EnchStone01", "enpw01"
CONF = os.path.join(run, "conf/map_athena.conf")
LINE = "npc: %s/testnpc/enchant_uncard.txt\n" % SP
orig = open(CONF).read()
SPAWN = (0x78, 0x7c, 0x22a, 0x22b, 0x7f9, 0x857, 0x858, 0x915, 0x9dd, 0x9fe, 0x9ff)
def uncard():
    """log in, click EnchUncard (getequipcardcnt + successremovecards on the armor); returns the dialog lines"""
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, load_lengths())
    s.map_sock.sendall(struct.pack("<H", 0x7d))
    ids = set()
    for pid, p in st.packets(3):
        if pid in SPAWN: ids.add(struct.unpack_from("<I", p, 2 if pid in (0x78, 0x7c, 0x22a, 0x22b) else 4)[0])
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    nid = 0
    for pid, p in st.packets(2):
        if pid == 0x95 and p[6:30].split(b"\0")[0] == b"EnchUncard": nid = struct.unpack_from("<I", p, 2)[0]
    s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1)); pk = list(st.packets(2))
    s.map_sock.sendall(struct.pack("<HI", 0x146, nid)); pk += list(st.packets(2))
    try: s.quit_game(wait=2)
    except Exception: pass
    return [p[8:].split(b"\0")[0].decode("latin-1") for pid, p in pk if pid == 0xb4]
SHIRT = 2301  # Cotton Shirt, 0 slots: the enchanters use the card slots above the item's own slots
def clean():
    sql("DELETE FROM inventory WHERE char_id IN (SELECT c.char_id FROM `char` c JOIN login l ON l.account_id=c.account_id WHERE l.userid='%s')" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def stats():
    """log in, return (atk, hit) from the initial 0xbd status packet"""
    s = enter_map(U, PW, N, log=lambda *a: None); st = Stream(s.map_sock, load_lengths())
    s.map_sock.sendall(struct.pack("<H", 0x7d))
    atk = hit = None
    for pid, p in st.packets(4):
        if pid == 0xbd: atk, hit = struct.unpack_from("<h", p, 16)[0], struct.unpack_from("<h", p, 32)[0]
    try: s.quit_game(wait=2)
    except Exception: pass
    return atk, hit
try:
    srv("stop"); clean()
    out = os.path.join(run, "map.out")
    mark = os.path.getsize(out) if os.path.exists(out) else 0
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 0)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,str,dex,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',7,80,40,5000,5000,300,300,50,40,'prontera',150,150,'prontera',150,150)" % (aid, N))
    cid = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % N))
    sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify) VALUES (%d,%d,1,16,1)" % (cid, SHIRT))
    srv("start"); time.sleep(3)
    log = open(out, encoding="latin-1", errors="replace").read()[mark:] if os.path.exists(out) else ""
    bad = [l for l in log.split("\n") if re.search(r"item_db|script", l, re.I) and re.search(r"\b(48[0-9]{2}|49[0-9]{2}|29[0-9]{3})\b", l)]
    check("no item/script load errors mention the stone ids", not bad, bad[:3])
    base = stats()
    srv("stop")
    sql("UPDATE inventory SET card3=4808 WHERE char_id=%d AND nameid=%d" % (cid, SHIRT))
    srv("start"); time.sleep(3)
    ench = stats()
    check("Fighting_Spirit4 in card slot 4: ATK +15, HIT +5", None not in base + ench and ench[0] - base[0] == 15 and ench[1] - base[1] == 5,
          (base, ench))
    # 4 card removal on a Cotton Shirt [1] with a Poring Card in its slot and the stone above it
    srv("stop")
    open(CONF, "w").write(orig + ("" if orig.endswith("\n") else "\n") + LINE)
    sql("DELETE FROM inventory WHERE char_id=%d" % cid)
    sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify,card0,card3) VALUES (%d,2302,1,16,1,4001,4808)" % cid)
    srv("start"); time.sleep(3)
    lines = uncard()
    srv("stop")
    inv = sql("SELECT nameid,card0,card1,card2,card3 FROM inventory WHERE char_id=%d ORDER BY nameid" % cid)
    rows = [tuple(int(x) for x in r.split()) for r in inv.split("\n") if r.strip()]
    check("getequipcardcnt counts the real card slot only (1)", "cnt 1" in lines, lines)
    check("the Poring Card came back as an item", any(r[0] == 4001 for r in rows), rows)
    check("the stone stayed on the shirt (card3 4808, card0 cleared)", (2302, 0, 0, 0, 4808) in rows, rows)
    check("the stone was not handed out as an item", not any(r[0] == 4808 for r in rows), rows)
finally:
    srv("stop"); clean(); open(CONF, "w").write(orig)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
