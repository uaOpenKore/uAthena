#!/usr/bin/env python3
"""rentmarket_e2e.py <run dir>: equipment rental between players (forum tid=253, S. 2026-12-02, Doc/rental_market.md).
Two players on two accounts, both at the Rental Broker in Prontera (148,88). The char-server sweep runs every 5 s here.
 1 the owner lists a +7 Knife [Poring Card]: price 1000/day, deposit 10000, up to 3 days, extendable
 2 the renter rents it for 2 days: pays 11000, gets a copy with the refine and the card and the rental's tag
   as expire time; the owner's income grows by 980 (2% fee)
 3 the owner can't rent its own listing (another char of the same account)
 4 online: the paid day ends at login -> the next day is paid (1000), the copy lives 24 h more, income +980
 5 offline: the paid day ends while the renter is away -> the char-server pays it from the DB the same way
 6 offline, booking over and the copy broken: the rental ends, the copy row goes, the deposit minus the repair
   (10000 - 5000) comes back, the listing is free again
 7 the renter rents again and gives it back early at the broker: the copy goes, the whole deposit comes back
 8 the owner takes its free item back: the +7 Knife with the Poring Card is in its inventory again
 9 the owner collects the income"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402,F401
from e2elib import Stream, load_lengths, enter_map  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
SPAWN = (0x78, 0x7c, 0x22a, 0x22b, 0x7f9, 0x857, 0x858, 0x915, 0x9dd, 0x9fe, 0x9ff)
PLAYERS = [("rmown1", "RentOwner1", "M"), ("rmren1", "RentRenter1", "M"), ("rmown1", "RentOwner2", "M")]
KNIFE, PORING = 1201, 4001
CHARCONF = os.path.join(run, "conf/import/char_conf.txt")

def clean():
    for u in ("rmown1", "rmren1"):
        sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) JOIN login l ON l.account_id=c.account_id WHERE l.userid='%s'" % u)
        sql("DELETE p FROM rental_payout p JOIN `char` c USING(char_id) JOIN login l ON l.account_id=c.account_id WHERE l.userid='%s'" % u)
        sql("DELETE r FROM rental_listing r JOIN login l ON l.account_id=r.owner_account_id WHERE l.userid='%s'" % u)
        sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u); sql("DELETE FROM login WHERE userid='%s'" % u)

def talk(user, name, choices):
    """log in, click the broker, answer menus (0xb7 -> 0xb8) and number inputs (0x142 -> 0x143) from choices in
    order, next (0xb5 -> 0xb9), close (0xb6 -> 0x146). Returns the dialog lines."""
    s = enter_map(user, "rmpw01", name, log=lambda *a: None); st = Stream(s.map_sock, load_lengths())
    s.map_sock.sendall(struct.pack("<H", 0x7d))
    ids = set()
    for pid, p in st.packets(3):
        if pid in SPAWN: ids.add(struct.unpack_from("<I", p, 2 if pid in (0x78, 0x7c, 0x22a, 0x22b) else 4)[0])
    for i in ids: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), i))
    nid = 0
    for pid, p in st.packets(2):
        if pid == 0x95 and p[6:30].split(b"\0")[0].startswith(b"Rental Broker"): nid = struct.unpack_from("<I", p, 2)[0]
    lines, q = [], (list(choices) if choices is not None else None)
    if nid and q is not None:
        s.map_sock.sendall(struct.pack("<HIB", 0x90, nid, 1))
        for _ in range(60):
            got = list(st.packets(1.5))
            if not got: break
            done = False
            for pid, p in got:
                if pid == 0xb4: lines.append(p[8:].split(b"\0")[0].decode("latin-1"))
                elif pid == 0xb5: s.map_sock.sendall(struct.pack("<HI", 0xb9, nid))
                elif pid == 0xb7: s.map_sock.sendall(struct.pack("<HIB", 0xb8, nid, q.pop(0) if q else 255))
                elif pid == 0x142: s.map_sock.sendall(struct.pack("<HIi", 0x143, nid, q.pop(0) if q else 0))
                elif pid == 0xb6: s.map_sock.sendall(struct.pack("<HI", 0x146, nid)); done = True
            if done: break
        list(st.packets(2))
    elif q is None:
        list(st.packets(3))
    try: s.quit_game(wait=2)
    except Exception: pass
    return lines

def zeny(cid): return int(sql("SELECT zeny FROM `char` WHERE char_id=%d" % cid))
def inv(cid): return [tuple(int(x) for x in r.split()) for r in sql(
    "SELECT nameid,refine,attribute,card0,expire_time FROM inventory WHERE char_id=%d ORDER BY nameid" % cid).split("\n") if r.strip()]
def listing(): return [r.split("\t") for r in sql("SELECT id,status,tag,paid_until,booked_until,renter_char_id FROM rental_listing r JOIN login l ON l.account_id=r.owner_account_id WHERE l.userid='rmown1'").split("\n") if r.strip()]
def payout(cid): v = sql("SELECT zeny FROM rental_payout WHERE char_id=%d" % cid); return int(v or 0)
def sweep(on):
    """the char-server's offline side on (every 5 s) or off (so that only the map-server can act)"""
    open(CHARCONF, "w").write(orig_conf + ("\nrental_market_interval: 5\n" if on else "\nrental_market: 0\n"))

orig_conf = open(CHARCONF).read()
try:
    srv("stop"); clean()
    sweep(True)
    cids = {}
    for u, n, sx in PLAYERS:
        if not sql("SELECT account_id FROM login WHERE userid='%s'" % u):
            sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', 'rmpw01', '%s', 'a@a.com', 0)" % (u, sx))
        aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % u))
        num = 1 if n == "RentOwner2" else 0
        sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,str,zeny,last_map,last_x,last_y,save_map,save_x,save_y) "
            "VALUES (%d,%d,'%s',0,30,10,500,500,50,50,50,100000,'prontera',148,90,'prontera',148,90)" % (aid, num, n))
        cids[n] = int(sql("SELECT char_id FROM `char` WHERE name='%s'" % n))
    O, R, O2 = cids["RentOwner1"], cids["RentRenter1"], cids["RentOwner2"]
    sql("INSERT INTO inventory (char_id,nameid,amount,equip,identify,refine,card0) VALUES (%d,%d,1,0,1,7,%d)" % (O, KNIFE, PORING))
    srv("start"); time.sleep(3)
    # warm-up logins: first-login rewards must not count
    for u, n, _ in PLAYERS: talk(u, n, None)
    z0 = {c: zeny(c) for c in (O, R, O2)}

    # 1 list: menu 4 Lend, item 1, price 1000, deposit 10000, 3 days, Yes (extendable), List it
    lines = talk("rmown1", "RentOwner1", [4, 1, 1000, 10000, 3, 1, 1])
    L = listing()
    check("1 the knife is listed (status 0) and left the owner's inventory", len(L) == 1 and L[0][1] == "0" and not any(r[0] == KNIFE for r in inv(O)),
          (L, inv(O), lines[-2:]))

    # 3 the owner's other char can't rent it (same account): menu 2, item 1, Rent it
    lines = talk("rmown1", "RentOwner2", [2, 1, 1])
    check("3 own account refused", "You can't rent your own equipment." in lines and zeny(O2) == z0[O2], lines[-2:])

    # 2 rent: menu 2 Rent, item 1, Rent it, 2 days, Rent it
    lines = talk("rmren1", "RentRenter1", [2, 1, 1, 2, 1])
    L = listing(); ri = inv(R)
    copy = [r for r in ri if r[0] == KNIFE]
    check("2 rented: renter paid deposit + first day (11000)", zeny(R) == z0[R] - 11000, (z0[R], zeny(R), lines[-3:]))
    check("2 the copy has refine 7, the card, and the tag as expire time", len(copy) == 1 and copy[0][1] == 7 and copy[0][3] == PORING
          and L and L[0][1] == "1" and int(L[0][2]) == copy[0][4], (copy, L))
    check("2 the owner's income: 980", payout(O) == 980, payout(O))
    tag0 = int(L[0][2]) if L else 0

    # 4 online day payment: the paid day is over when the renter logs in (the offline side off: the map-server pays)
    srv("stop"); sweep(False)
    past = int(time.time()) - 60
    sql("UPDATE rental_listing SET tag=%d, paid_until=%d WHERE status=1" % (past, past))
    sql("UPDATE inventory SET expire_time=%d WHERE char_id=%d AND nameid=%d" % (past, R, KNIFE))
    zr = zeny(R)
    srv("start"); time.sleep(3)
    talk("rmren1", "RentRenter1", None)
    srv("stop")
    L = listing(); copy = [r for r in inv(R) if r[0] == KNIFE]
    check("4 online: one more day paid (1000), copy lives ~24 h more", zeny(R) == zr - 1000 and copy and copy[0][4] >= past + 86400
          and L and int(L[0][2]) == copy[0][4], (zr, zeny(R), copy, L))
    check("4 income 980 more", payout(O) == 1960, payout(O))

    # 5 offline day payment by the char-server sweep
    sweep(True)
    past = int(time.time()) - 60
    sql("UPDATE rental_listing SET tag=%d, paid_until=%d WHERE status=1" % (past, past))
    sql("UPDATE inventory SET expire_time=%d WHERE char_id=%d AND nameid=%d" % (past, R, KNIFE))
    zr = zeny(R)
    srv("start"); time.sleep(25)
    srv("stop")
    L = listing(); copy = [r for r in inv(R) if r[0] == KNIFE]
    check("5 offline: the char-server paid one more day (1000), copy moved on", zeny(R) == zr - 1000 and copy and copy[0][4] >= past + 86400
          and L and int(L[0][2]) == copy[0][4], (zr, zeny(R), copy, L))
    check("5 income 980 more", payout(O) == 2940, payout(O))

    # 6 offline end: booking over, copy broken -> copy row gone, deposit - 5000 back, listing free
    past = int(time.time()) - 60
    sql("UPDATE rental_listing SET tag=%d, paid_until=%d, booked_until=%d WHERE status=1" % (past, past, past))
    sql("UPDATE inventory SET expire_time=%d, attribute=1 WHERE char_id=%d AND nameid=%d" % (past, R, KNIFE))
    zr = zeny(R)
    srv("start"); time.sleep(25)
    srv("stop")
    L = listing()
    check("6 offline end: the copy is gone, the listing is free", not any(r[0] == KNIFE for r in inv(R)) and L and L[0][1] == "0", (inv(R), L))
    check("6 deposit back minus the repair (5000)", zeny(R) == zr + 5000, (zr, zeny(R)))

    # 7 rent again (1 day) and give it back early: menu 3 My rentals, item 1, Return it now, Yes
    srv("start"); time.sleep(3)
    zr = zeny(R)
    talk("rmren1", "RentRenter1", [2, 1, 1, 1, 1])
    lines = talk("rmren1", "RentRenter1", [3, 1, 1, 1])
    srv("stop")
    L = listing()
    check("7 early return: copy gone, listing free, whole deposit back (paid 11000, got 10000)",
          not any(r[0] == KNIFE for r in inv(R)) and L and L[0][1] == "0" and zeny(R) == zr - 1000, (inv(R), L, zr, zeny(R), lines[-4:]))

    # 8 the owner takes it back: menu 5 My listed, item 1, Take it back
    srv("start"); time.sleep(3)
    lines = talk("rmown1", "RentOwner1", [5, 1, 1])
    # 9 income: menu 6, Take it
    zo = zeny(O)
    pay = payout(O)
    lines2 = talk("rmown1", "RentOwner1", [6, 1])
    srv("stop")
    knife = [r for r in inv(O) if r[0] == KNIFE]
    check("8 the owner has its +7 Knife [Poring Card] back, no listing left", knife and knife[0][1] == 7 and knife[0][3] == PORING and knife[0][4] == 0
          and not listing(), (knife, listing(), lines[-2:]))
    check("9 income collected (%d)" % pay, zeny(O) == zo + pay and payout(O) == 0, (zo, zeny(O), pay, payout(O), lines2[-2:]))
finally:
    srv("stop"); clean(); open(CHARCONF, "w").write(orig_conf)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
