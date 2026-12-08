#!/usr/bin/env python3
"""venddup_e2e.py <run dir>: one cart slot can not be put into a shop twice (S. 2026-12-08: identical rings in a shop,
picking one picked them all - several rows shared one cart index).
Vendor ATVend sends 0x1b2 with cart slot 0 twice and slot 1 once.
 1 the shop opens
 2 the buyer's list (0x133) has 2 rows, not 3
 3 the rows have different cart indexes"""
import os, re, struct, subprocess, sys, time
sys.path.insert(0, "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad/c1/e2e")
import rostub  # noqa: E402
if os.environ.get("STAND_PORTS"):  # e.g. 6900,6121,5121 for a default-port run dir
    rostub.LOGIN_PORT, rostub.CHAR_PORT, rostub.MAP_PORT = map(int, os.environ["STAND_PORTS"].split(","))
from e2elib import Stream, chat, enter_map, load_lengths, messages  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
if os.environ.get("MYSQL_FROM_CONF"):  # a run dir on another DB: take host/port/user/password from its inter_athena.conf
    _c = dict(l.split(":", 1) for l in open(os.path.join(run, "conf", "inter_athena.conf")) if ":" in l and not l.startswith("//"))
    _g = lambda k: _c[k].strip()
    MYSQL = ["mysql", "--no-defaults", "-h" + _g("map_server_ip"), "-P" + _g("map_server_port"), "-u" + _g("map_server_id"),
             "-p" + _g("map_server_pw"), _g("map_server_db"), "-N", "-B", "-e"]
L = load_lengths()
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % d) if d and not c else ""), flush=True); ok = ok and c
def maplog(): return open(os.path.join(run, "map.out"), errors="replace").read()
def stop(): subprocess.run([os.path.join(SP, "srv.sh"), "stop", run], stdout=subprocess.DEVNULL)
def start():
    mark = "Map Server is now online"
    n0 = maplog().count(mark) if os.path.exists(os.path.join(run, "map.out")) else 0
    subprocess.run([os.path.join(SP, "srv.sh"), "start", run], stdout=subprocess.DEVNULL)
    for _ in range(120):  # until this start's map-server is up (8 s on the audit stand, ~25 s with the full npc set)
        time.sleep(1)
        if maplog().count(mark) > n0: break
    time.sleep(2)

POT, APPLE = 501, 512
def cid(name): return sql("SELECT char_id FROM `char` WHERE name='%s'" % name)
def aid(name): return sql("SELECT account_id FROM `char` WHERE name='%s'" % name)
def setup():
    for u, n in (("atvend", "ATVend"), ("atbuy", "ATBuy")):
        if sql("SELECT COUNT(*) FROM login WHERE userid='%s'" % u) == "0":
            try: rostub.Session(u + "_M", "atpass1", log=lambda *a: None).login()
            except Exception: pass
            time.sleep(11)  # allowed_regs: 1 registration per 10 s
        if not cid(n):
            s = enter_map(u, "atpass1", n, log=lambda *a: None); s.quit_game(wait=2)
    time.sleep(3)
def stock():
    """(while stopped) the vendor: Merchant at prontera 150,150 with Vending, a cart; the buyer next to it."""
    v, b = cid("ATVend"), cid("ATBuy")
    sql("UPDATE login SET level=0 WHERE userid IN ('atvend','atbuy')")
    sql("UPDATE `char` SET class=5, job_level=40, base_level=50, `option`=8, zeny=1000, last_map='prontera', last_x=150, last_y=150, online=0 WHERE char_id=%s" % v)
    sql("UPDATE `char` SET zeny=1000000, last_map='prontera', last_x=151, last_y=150, online=0 WHERE char_id=%s" % b)
    sql("REPLACE INTO skill (char_id, id, lv) VALUES (%s, 1, 9), (%s, 36, 10), (%s, 37, 10), (%s, 39, 10), (%s, 41, 10)" % (v, v, v, v, v))
    sql("DELETE FROM cart_inventory WHERE char_id=%s" % v); sql("DELETE FROM inventory WHERE char_id=%s AND nameid IN (%d,%d)" % (b, POT, APPLE))
    sql("INSERT INTO cart_inventory (char_id, nameid, amount, identify) VALUES (%s, %d, 50, 1), (%s, %d, 30, 1)" % (v, POT, v, APPLE))
    sql("DELETE FROM autotrade_shop WHERE char_id=%s" % v); sql("DELETE FROM autotrade_item WHERE char_id=%s" % v)

class Client:
    def __init__(self, user, name):
        self.name = name
        self.s = enter_map(user, "atpass1", name, log=lambda *a: None)
        self.st = Stream(self.s.map_sock, L); self.pk = []; self.closed = False
    def pump(self, sec):
        try:
            for pid, p in self.st.packets(sec): self.pk.append((pid, p))
        except (ConnectionError, OSError):
            self.closed = True
    def send(self, b): self.s.map_sock.sendall(b)
    def quit(self):
        try: self.s.quit_game(wait=2)
        except Exception: pass
def board(c, vid):
    return [p[6:86].split(b"\0")[0].decode("latin-1") for pid, p in c.pk if pid == 0x131 and struct.unpack_from("<I", p, 2)[0] == vid]
def vlist(c, vid):
    """{nameid: (price, amount, index)} from the last 0x133 for vid."""
    last = None
    for pid, p in c.pk:
        if pid == 0x133 and struct.unpack_from("<I", p, 4)[0] == vid: last = p
    out = {}
    if last:
        for off in range(8, len(last), 22):
            price, amount, idx, typ, nameid = struct.unpack_from("<IHHBH", last, off)
            out[nameid] = (price, amount, idx)
    return out
def shop_rows(v): return sql("SELECT nameid, amount, price FROM autotrade_item WHERE char_id=%s ORDER BY nameid" % v)

try:
    stop(); start(); setup(); stop(); stock(); start()
    v, b, va = cid("ATVend"), cid("ATBuy"), int(aid("ATVend"))
    vend = Client("atvend", "ATVend"); vend.pump(3)
    items = struct.pack("<HHI", 0 + 2, 1, 1000) + struct.pack("<HHI", 0 + 2, 1, 1000) + struct.pack("<HHI", 1 + 2, 1, 500)
    vend.send(struct.pack("<HH80sB", 0x1b2, 85 + len(items), b"Dup test", 1) + items); vend.pump(2)
    check("1 the shop opens (0x136 to the vendor)", any(pid == 0x136 for pid, _ in vend.pk))
    buy = Client("atbuy", "ATBuy"); buy.pump(3)
    buy.send(struct.pack("<HI", 0x130, va)); buy.pump(2)
    last = None
    for pid, p in buy.pk:
        if pid == 0x133 and struct.unpack_from("<I", p, 4)[0] == va: last = p
    rows = [struct.unpack_from("<IHHBH", last, off) for off in range(8, len(last), 22)] if last else []
    check("2 the buyer sees 2 rows", len(rows) == 2, "rows=%r" % (rows,))
    idx = [r[2] for r in rows]
    check("3 the rows have different cart indexes", len(set(idx)) == len(idx), "idx=%r" % (idx,))
    buy.quit(); vend.quit()
finally:
    stop()
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
