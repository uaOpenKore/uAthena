#!/usr/bin/env python3
"""cartstorage_e2e.py <run dir>: items go straight between the pushcart and the storage (S. 15.12), the packets
BornRok sends on a drag between the two windows (0x129 cart -> storage, 0x128 storage -> cart).
 1 3 of 10 Red Potions from the cart to the storage: cart 7, storage 3 (in the DB after logout)
 2 2 of 5 Orange Potions from the storage to the cart: storage 3, cart 2
 3 a whole stack of a single (non-stackable) item from the cart to the storage"""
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
SEEN = []
L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
U, N, PW = "cartst1", "CartSt1", "cstpw01"
def clean():
    sql("DELETE i FROM cart_inventory i JOIN `char` c USING(char_id) WHERE c.name='%s'" % N)
    sql("DELETE s FROM storage s JOIN login l USING(account_id) WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
def lists(st, secs):
    """index -> (nameid, amount) for the cart and the storage item lists (stackable + equipment)."""
    cart, stor = {}, {}
    for pid, p in st.packets(secs):
        SEEN.append(hex(pid))
        if pid in (0x1ef, 0x1f0):  # stackable: index(2) nameid(2) type(1) identify(1) amount(2) equip(2) cards(8) = 18
            d = cart if pid == 0x1ef else stor
            for o in range(4, len(p) - 17, 18):
                i, nid = struct.unpack_from("<HH", p, o); d[i] = (nid, struct.unpack_from("<H", p, o + 6)[0])
        if pid in (0x122, 0xa6):  # equipment: index(2) nameid(2) ... 20 bytes, amount 1
            d = cart if pid == 0x122 else stor
            for o in range(4, len(p) - 19, 20):
                i, nid = struct.unpack_from("<HH", p, o); d[i] = (nid, 1)
    return cart, stor
def dbcart(nid): return sql("SELECT IFNULL(SUM(amount),0) FROM cart_inventory i JOIN `char` c USING(char_id) WHERE c.name='%s' AND nameid=%d" % (N, nid))
def dbstor(nid): return sql("SELECT IFNULL(SUM(amount),0) FROM storage s JOIN login l USING(account_id) WHERE l.userid='%s' AND nameid=%d" % (U, nid))
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,`option`,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'%s',5,50,40,2000,2000,200,200,8,'prontera',150,190,'prontera',150,190)" % (aid, N))
    cid = sql("SELECT char_id FROM `char` WHERE name='%s'" % N)
    sql("INSERT INTO cart_inventory (char_id,nameid,amount,identify) VALUES (%s,501,10,1),(%s,1201,1,1)" % (cid, cid))
    sql("INSERT INTO storage (account_id,nameid,amount,identify) VALUES (%d,502,5,1)" % aid)
    srv("start"); time.sleep(8)
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0)
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L)
    cart, _ = lists(st, 3)
    msg = ("%s : @storage" % N).encode() + b"\0"  # packet_ver 22: chat is 0xf3, storage close 0x193
    s.map_sock.sendall(struct.pack("<HH", 0xf3, 4 + len(msg)) + msg)
    _, stor = lists(st, 3)
    ci = next((i for i, v in cart.items() if v[0] == 501), None)
    si = next((i for i, v in stor.items() if v[0] == 502), None)
    wi = next((i for i, v in cart.items() if v[0] == 1201), None)
    if ci is None or si is None or wi is None:
        check("setup: cart and storage lists seen", False, (cart, stor, SEEN[-15:]))
    else:
        s.map_sock.sendall(struct.pack("<HHI", 0x129, ci, 3))
        s.map_sock.sendall(struct.pack("<HHI", 0x128, si, 2))
        s.map_sock.sendall(struct.pack("<HHI", 0x129, wi, 1))
        list(st.packets(2))
        s.map_sock.sendall(struct.pack("<H", 0x193))  # close the storage (saves it)
        list(st.packets(2))
    try: s.quit_game(wait=2)
    except Exception: pass
    time.sleep(2); srv("stop")
    check("1 cart -> storage 3 Red Potions", (dbcart(501), dbstor(501)) == ("7", "3"), (dbcart(501), dbstor(501)))
    check("2 storage -> cart 2 Orange Potions", (dbstor(502), dbcart(502)) == ("3", "2"), (dbstor(502), dbcart(502)))
    check("3 cart -> storage a Knife", (dbcart(1201), dbstor(1201)) == ("0", "1"), (dbcart(1201), dbstor(1201)))
finally:
    srv("stop"); clean()
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
