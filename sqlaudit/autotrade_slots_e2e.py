#!/usr/bin/env python3
"""autotrade_slots_e2e.py <run dir>: a restored autotrade shop finds its goods by what they are, not by the old
cart slot (prod 2026-12-03, S.: "у одного игрока в автотрейде слетают вещи с вендинга в карт").
The char-server loads cart_inventory densely, so a cart slot emptied by a sale (or any reordering) moves every
later item down one slot at the next start; the shop rows still point at the old slots and those goods were
dropped from the shop -- they stay in the cart, the shop shrinks.
Vendor ATVend (as in autotrade_e2e): a cart with 50 Red Potions, 30 Apples, a +0 Knife (not for sale) and a +7
Knife with a Poring Card; the shop sells the potions, the apples and the +7 Knife.
 1 the buyer buys all 30 apples: the apple slot of the cart is empty now
 2 a restart: the shop is back with the potions AND the +7 Knife (its cart slot moved)
 3 the Knife sold is the +7 one with the card, not the +0 one (it is found by refine/cards, not by item id)
 4 without the refine/card columns (old tables): a moved Knife has two candidates -- it is not sold at all,
   never the wrong one; a moved item with one candidate (the potions) is still found"""
import os, struct, subprocess, sys, time
sys.path.insert(0, "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, chat, enter_map, load_lengths  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
L = load_lengths()
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % d) if d and not c else ""), flush=True); ok = ok and c
def stop(): subprocess.run([os.path.join(SP, "srv.sh"), "stop", run], stdout=subprocess.DEVNULL)
def start(): subprocess.run([os.path.join(SP, "srv.sh"), "start", run], stdout=subprocess.DEVNULL); time.sleep(8)
POT, APPLE, KNIFE, PORING_CARD = 501, 512, 1201, 4001
COLS = ["refine", "attribute", "card0", "card1", "card2", "card3"]
def cid(name): return sql("SELECT char_id FROM `char` WHERE name='%s'" % name)
def aid(name): return sql("SELECT account_id FROM `char` WHERE name='%s'" % name)
def cols(on):
    have = sql("SHOW COLUMNS FROM autotrade_item LIKE 'card3'") != ""
    if on and not have:
        sql(open(os.path.join("/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad/tick64/sql-files",
                              "upgrade_2026-11-21_autotrade_cards.sql")).read())
    if not on and have:
        sql("ALTER TABLE autotrade_item " + ", ".join("DROP COLUMN `%s`" % c for c in COLS))
def setup():
    sql(open(os.path.join("/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad/tick64/sql-files",
                          "upgrade_2026-11-21_autotrade.sql")).read())  # other tests may have dropped the tables
    for u, n in (("atvend", "ATVend"), ("atbuy", "ATBuy")):
        if sql("SELECT COUNT(*) FROM login WHERE userid='%s'" % u) == "0":
            try: rostub.Session(u + "_M", "atpass1", log=lambda *a: None).login()
            except Exception: pass
            time.sleep(0.5)
        if not cid(n):
            s = enter_map(u, "atpass1", n, log=lambda *a: None); s.quit_game(wait=2)
    time.sleep(3)
def stock():
    v, b = cid("ATVend"), cid("ATBuy")
    sql("UPDATE login SET level=0 WHERE userid IN ('atvend','atbuy')")
    sql("UPDATE `char` SET class=5, job_level=40, base_level=50, `option`=8, zeny=1000, last_map='prontera', last_x=150, last_y=150, online=0 WHERE char_id=%s" % v)
    sql("UPDATE `char` SET zeny=1000000, last_map='prontera', last_x=151, last_y=150, online=0 WHERE char_id=%s" % b)
    sql("REPLACE INTO skill (char_id, id, lv) VALUES (%s, 1, 9), (%s, 36, 10), (%s, 37, 10), (%s, 39, 10), (%s, 41, 10)" % (v, v, v, v, v))
    sql("DELETE FROM cart_inventory WHERE char_id=%s" % v)
    sql("DELETE FROM inventory WHERE char_id=%s AND nameid IN (%d,%d,%d)" % (b, POT, APPLE, KNIFE))
    # rows go in this order, so the cart slots are 0 potions, 1 apples, 2 the +0 Knife, 3 the +7 Knife
    sql("INSERT INTO cart_inventory (char_id, nameid, amount, identify) VALUES (%s, %d, 50, 1)" % (v, POT))
    sql("INSERT INTO cart_inventory (char_id, nameid, amount, identify) VALUES (%s, %d, 30, 1)" % (v, APPLE))
    sql("INSERT INTO cart_inventory (char_id, nameid, amount, identify, refine) VALUES (%s, %d, 1, 1, 0)" % (v, KNIFE))
    sql("INSERT INTO cart_inventory (char_id, nameid, amount, identify, refine, card0) VALUES (%s, %d, 1, 1, 7, %d)" % (v, KNIFE, PORING_CARD))
    sql("DELETE FROM autotrade_shop WHERE char_id=%s" % v); sql("DELETE FROM autotrade_item WHERE char_id=%s" % v)

class Client:
    def __init__(self, user, name):
        self.s = enter_map(user, "atpass1", name, log=lambda *a: None)
        self.st = Stream(self.s.map_sock, L); self.pk = []
    def pump(self, sec):
        try:
            for pid, p in self.st.packets(sec): self.pk.append((pid, p))
        except (ConnectionError, OSError):
            pass
    def send(self, b): self.s.map_sock.sendall(b)
    def quit(self):
        try: self.s.quit_game(wait=2)
        except Exception: pass
def vlist(c, vid):
    """[(nameid, price, amount, index, refine, card0)] from the last 0x133 for vid."""
    last = None
    for pid, p in c.pk:
        if pid == 0x133 and struct.unpack_from("<I", p, 4)[0] == vid: last = p
    out = []
    if last:
        for off in range(8, len(last), 22):
            price, amount, idx, typ, nameid, ident, attr, refine, card0 = struct.unpack_from("<IHHBHBBBH", last, off)
            out.append((nameid, price, amount, idx, refine, card0))
    return out
def by_id(vl, nameid): return [x for x in vl if x[0] == nameid]

def round_(with_cols):
    """open the shop, sell out the apples, restart; the 0x133 list after the restart."""
    stop(); cols(with_cols); stock(); start()
    v = cid("ATVend"); va = 2000000000 + int(v)  # the shop's unit id (AUTOTRADE_ID, S. 15.12: shops have their own ids)
    vend = Client("atvend", "ATVend"); vend.pump(3)
    items = (struct.pack("<HHI", 0 + 2, 50, 100) + struct.pack("<HHI", 1 + 2, 30, 50) +
             struct.pack("<HHI", 3 + 2, 1, 7000))
    vend.send(struct.pack("<HH80sB", 0x1b2, 85 + len(items), b"Slots", 1) + items); vend.pump(2)
    chat(vend.s.map_sock, "ATVend", "@autotrade"); vend.pump(3); time.sleep(2)
    buy = Client("atbuy", "ATBuy"); buy.pump(4)
    buy.send(struct.pack("<HI", 0x130, va)); buy.pump(2)
    ap = by_id(vlist(buy, va), APPLE)
    if ap:
        buy.send(struct.pack("<HHIHH", 0x134, 12, va, 30, ap[0][3])); buy.pump(3)
    buy.quit(); time.sleep(3)
    got = sql("SELECT SUM(amount) FROM inventory WHERE char_id=%s AND nameid=%d" % (cid("ATBuy"), APPLE))
    stop(); start()
    buy = Client("atbuy", "ATBuy"); buy.pump(5)
    buy.send(struct.pack("<HI", 0x130, va)); buy.pump(2)
    vl = vlist(buy, va); buy.quit()
    return got, vl

try:
    stop(); start(); setup()
    got, vl = round_(True)
    check("1 the buyer bought all 30 apples (the apple cart slot is empty)", got == "30", "got=%r" % got)
    pot, kn = by_id(vl, POT), by_id(vl, KNIFE)
    check("2a after the restart the potions are still sold", len(pot) == 1 and pot[0][1:3] == (100, 50), "list=%s" % vl)
    check("2b and the Knife (its cart slot moved from 3 to 2)", len(kn) == 1, "list=%s" % vl)
    check("3 the Knife sold is the +7 one with the Poring Card", len(kn) == 1 and kn[0][4] == 7 and kn[0][5] == PORING_CARD
          and kn[0][1] == 7000, "list=%s" % vl)
    got, vl = round_(False)
    pot, kn = by_id(vl, POT), by_id(vl, KNIFE)
    check("4a without the refine/card columns: the potions (one candidate) are found", len(pot) == 1 and pot[0][1:3] == (100, 50),
          "list=%s" % vl)
    check("4b and the moved Knife (two candidates) is not sold, never the +0 one", not [k for k in kn if k[4] != 7],
          "list=%s" % vl)
finally:
    stop(); cols(True)
sys.exit(0 if ok else 1)
