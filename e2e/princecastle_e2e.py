#!/usr/bin/env python3
"""princecastle_e2e.py <run dir>: the princes quest (npc/backport/quests/quests_morocc.txt) on OUR prt_castle
(the old 200x200 map; the quest was written for the renewal castle, every NPC and warp of its wing was off
the map). S. 15.12: its NPCs placed in the current castle, content unchanged.
 0 the map-server loads quests_morocc.txt without errors
 1 each prince room: a GM warped to its arrival cell sees its princes on their cells
 2 S. 16.12 («там порталы на проходе - не удобно ходить ... если это дубли, то тогда их убрать совсем»): the wing's 15
   walk-through warps are gone (every room is reached through the castle's own doors): standing on their old cells
   moves nobody and no unit stands there
 3 a door of the corridor: at quest step 15 Eisen's door (old 318,276) leads to his 2nd room (old 318,309)
 4 the 7 prince doors stand in the central room's side alcoves (off the way to the throne) and take only the
   players on the quest (nk_prince 5+, as Guard#princein); with nk_prince 0 a door moves nobody
 5 Guard#princein no longer stands next to NoobKeeper (176,171)"""
import os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/e2e/tools")
import rostub  # noqa: E402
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
L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
U, PW = "prcgm", "prcpw1"

DOORS = [("Erich", (96, 125), (139, 109)), ("Urgen", (95, 114), (50, 29)), ("Helmut", (105, 122), (154, 31)),
         ("Ern", (98, 122), (95, 94)), ("Poe", (108, 122), (178, 103)), ("Peter", (107, 125), (40, 158))]
# (arrival, {sprite: what}) per room, as placed (old coordinates in the comments)
ROOMS = [  # arrival, {cell: NPC} of the NPCs shown from the start (the quest shows the rest per step)
    ("Eisen (318,368)", (34, 160), {(30, 165): "Prince#eisen"}),
    ("Ern (368,308)", (95, 94), {(95, 98): "Prince#ern"}),
    ("Erich (274,368)", (139, 109), {(137, 116): "Prince", (139, 113): "Servant#hans"}),
    ("Helmut (290,208)", (154, 31), {(153, 24): "Prince#helmut", (152, 31): "Calbern"}),
    ("Poe (390,208)", (178, 103), {(179, 100): "Prince#poe"}),
    ("Peter (366,368)", (40, 158), {(38, 165): "Prince#peter"}),
    ("Urgen (340,208)", (50, 29), {(49, 23): "Prince#urgen"}),
]
# the removed walk-through warps: (what, cell, where it led)
WARPS = [
    ("passage: out to the entrance room", (23, 100), (176, 167)),
    ("passage: to the nobles", (23, 110), (62, 98)),
    ("nobles: back to the passage", (55, 97), (24, 107)),
    ("passage: to the corridor (upper)", (31, 108), (97, 122)),
    ("passage: to the corridor (lower)", (31, 103), (106, 122)),
    ("corridor: back to the passage (left)", (95, 124), (28, 108)),
    ("corridor: back to the passage (right)", (108, 124), (28, 103)),
    ("Eisen's room: out to the corridor", (33, 156), (100, 116)),
    ("Eisen's 2nd room: out to the corridor", (37, 23), (100, 116)),
    ("Ern's room: out", (94, 90), (104, 116)),
    ("Erich's room: out", (138, 105), (96, 116)),
    ("Helmut's room: out", (153, 36), (102, 116)),
    ("Poe's room: out", (177, 108), (106, 116)),
    ("Peter's room: out", (39, 154), (108, 116)),
    ("Urgen's room: out", (50, 34), (98, 116)),
]

class C:
    def __init__(self):
        self.s = rostub.Session(U, PW, log=lambda *a: None)
        self.s.login(); self.s.char_enter(); self.s.select_char(0)
        assert self.s.map_enter()[0] == "ok"
        self.st = Stream(self.s.map_sock, L); self.pk = []
    def pump(self, t):
        try:
            for x in self.st.packets(t): self.pk.append(x)
        except (ConnectionError, OSError): pass
    def chat(self, text):
        msg = ("PrcGM : %s" % text).encode() + b"\0"; self.s.map_sock.sendall(struct.pack("<HH", 0xf3, 4 + len(msg)) + msg)
    def warp(self, x, y):
        self.pk.clear(); self.chat("@warp prt_castle %d %d" % (x, y)); self.pump(1)
        self.s.map_sock.sendall(struct.pack("<H", 0x7d)); self.pump(2)
        if sum(1 for pid, _ in self.pk if pid == 0x91) > 1:  # a warp portal moved it again: that load too
            self.s.map_sock.sendall(struct.pack("<H", 0x7d)); self.pump(1)
    def where(self):
        """The last map change (0x91): (map, x, y)."""
        last = None
        for pid, p in self.pk:
            if pid == 0x91: last = (p[2:18].split(b"\0")[0].decode(), struct.unpack_from("<H", p, 18)[0], struct.unpack_from("<H", p, 20)[0])
        return last
    def cells(self, off=46):
        """Cells of the units standing in view (0x78, packet_ver 22: the packed position at offset 46)."""
        out = set()
        for pid, p in self.pk:
            if pid == 0x78 and len(p) >= off + 3:
                b0, b1, b2 = p[off], p[off + 1], p[off + 2]
                out.add(((b0 << 2) | (b1 >> 6), ((b1 & 0x3f) << 4) | (b2 >> 4)))
        return out
    def sprites(self):
        return {struct.unpack_from("<H", p, 14)[0] for pid, p in self.pk if pid in (0x78, 0x7c, 0x22a, 0x22b) and len(p) > 16}

try:
    srv("stop")
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', 99)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'PrcGM',0,99,50,9000,9000,900,900,'prt_castle',101,160,'prt_castle',101,160)" % aid)
    cid = sql("SELECT char_id FROM `char` WHERE name='PrcGM'")
    sql("INSERT INTO global_reg_value (char_id, str, value, type, account_id) VALUES (%s, 'nkprince_eisen', '15', 3, 0)" % cid)
    sql("INSERT INTO global_reg_value (char_id, str, value, type, account_id) VALUES (%s, 'nk_prince', '0', 3, 0)" % cid)
    log0 = os.path.getsize(os.path.join(run, "map.out")) if os.path.exists(os.path.join(run, "map.out")) else 0
    srv("start"); time.sleep(10)
    tail = open(os.path.join(run, "map.out"), errors="replace").read()[log0:]
    errs = [l for l in tail.split("\n") if "quests_morocc" in l]
    check("0 quests_morocc.txt loads without errors", not errs, errs[:5])
    c = C(); c.pump(2)
    for name, (x, y), want in ROOMS:
        c.warp(x, y)
        seen = c.cells()
        miss = [w for cell, w in want.items() if cell not in seen]
        check("1 %s room at %d,%d: %s" % (name, x, y, ", ".join(want.values())), not miss and c.where() == ("prt_castle.gat", x, y) or (not miss and c.where() and c.where()[1:] == (x, y)),
              (miss, c.where()))
    for name, (x, y), dest in WARPS:
        c.warp(x, y); c.pump(1)
        w = c.where()
        check("2 gone: %s %d,%d (led to %d,%d): stays, no unit there" % (name, x, y, dest[0], dest[1]),
              w is not None and w[1:] == (x, y) and (x, y) not in c.cells(), (w, sorted(c.cells())[:12]))
    for name, (x, y), dest in DOORS:  # nk_prince 0: not on the quest
        c.warp(x, y); c.pump(1); w = c.where()
        check("4 not on the quest: %s's door %d,%d moves nobody" % (name, x, y), w is not None and w[1:] == (x, y), w)
    c.warp(95, 122); w = c.where()
    check("4 not on the quest: Eisen's door 95,122 moves nobody", w is not None and w[1:] == (95, 122), w)
    c.warp(176, 166); c.pump(1); cl = c.cells()
    check("5 Guard#princein off NoobKeeper: 174,170 and 176,171", (174, 170) in cl and (176, 170) not in cl, sorted(x for x in cl if x[1] > 160))
    c.s.quit_game(wait=2)
    sql("UPDATE global_reg_value SET value='5' WHERE char_id=%s AND str='nk_prince'" % cid)
    c = C(); c.pump(2)
    for name, (x, y), dest in DOORS:  # nk_prince 5: on the quest
        c.warp(x, y); c.pump(1); w = c.where()
        check("4 on the quest: %s's door %d,%d -> %d,%d" % (name, x, y, dest[0], dest[1]), w is not None and w[1:] == dest, w)
    c.warp(95, 122); w = c.where()
    check("3 step 15: Eisen's door 95,122 -> his 2nd room 38,28", w is not None and w[1:] == (38, 28), w)
    c.s.quit_game(wait=2)
finally:
    srv("stop")
    sql("DELETE g FROM global_reg_value g JOIN `char` c USING(char_id) JOIN login l ON l.account_id=c.account_id WHERE l.userid='%s'" % U)
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
