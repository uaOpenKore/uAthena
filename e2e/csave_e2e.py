#!/usr/bin/env python3
"""csave_e2e.py <run-dir> <PacketTable.cpp>: the char-server saves on their own lane (S. 07.12 "1 - делай").
A trigger makes every save that changes zeny sleep 3 s in the DB (prod 6.12: 0.2-0.6 s writes for hours).
 1 A changes zeny + gets items, logs out: its final save is slow in the DB
 2 right after, B logs in, lists and selects its character: answered at once (the main loop did not wait)
 3 A logs in again at once: its load waits for its own save, then has the new zeny and the items
 4 the char-server logged no slow_loop while the DB was slow"""
import os, re, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths
RUN, L = sys.argv[1], load_lengths(sys.argv[2])
def sql(q):
    return subprocess.run(["mysql", "-N", "-B", "ragnarok"], input="DELIMITER //\n" + q + "//\n", stdout=subprocess.PIPE, text=True).stdout.strip()
res = []
def check(name, ok, info=""):
    res.append(ok); print("%s  %s  %s" % ("ok  " if ok else "FAIL", name, info), flush=True)

LAST_PET = [None]
def enter(user):
    s = rostub.Session(user, "e2epass1", log=lambda *a: None)
    tl = time.time()
    for k in range(15):
        try: s.login(); break
        except RuntimeError:
            if k == 14: raise
            time.sleep(1)
    t0 = time.time()
    print('   %s login %.2f s' % (user, t0 - tl))
    _, (kind, chars) = s.char_enter()
    s.select_char(chars[0][0])
    t_sel = time.time() - t0
    assert s.map_enter()[0] == "ok"
    st = Stream(s.map_sock, L)
    s.map_sock.sendall(struct.pack('<H', 0x7D))  # map loaded: the server sends the status and the inventory
    zeny, items = None, {}
    for pid, p in st.packets(3):
        if pid == 0x91: s.map_sock.sendall(struct.pack('<H', 0x7D))
        if pid == 0xb1 and struct.unpack_from('<H', p, 2)[0] == 20: zeny = struct.unpack_from('<I', p, 4)[0]
        if pid == 0x1a2: LAST_PET[0] = struct.unpack_from("<H", p, 31)[0]
        if pid in (0x1ee, 0xa3):  # stackable inventory list
            n = (len(p) - 4) // 18 if pid == 0x1ee else (len(p) - 4) // 10
            for i in range(n):
                off = 4 + i * (18 if pid == 0x1ee else 10)
                nid, amt = struct.unpack_from('<H', p, off + 2)[0], struct.unpack_from('<H', p, off + 6)[0]
                items[nid] = items.get(nid, 0) + amt
    return s, st, zeny, items, t_sel

mark = os.path.getsize(os.path.join(RUN, "char.out"))
sql("DROP TRIGGER IF EXISTS csave_slow")
sql("CREATE TRIGGER csave_slow BEFORE UPDATE ON `char` FOR EACH ROW IF NEW.zeny <> OLD.zeny THEN SET @csave_d = SLEEP(3); END IF")
sql("DROP TRIGGER IF EXISTS csave_slow_reg")
sql("CREATE TRIGGER csave_slow_reg BEFORE INSERT ON `global_reg_value` FOR EACH ROW IF NEW.str LIKE 'csave_%' OR NEW.str LIKE '#csave_%' THEN SET @csave_d = SLEEP(3); END IF")
def regs(sock, st, text):
    msg = text.encode() + b"\0"
    sock.sendall(struct.pack("<HH", 0x96, 28 + len(msg)) + rostub._fixed("npc:CsaveTest", 24) + msg)
    for pid, p in st.packets(1.5):
        if pid in (0x8E, 0x17F):
            t = p[4:].split(b"\0")[0].decode("latin-1")
            if t.startswith("csave "):
                return tuple(int(x) for x in t.split()[1:3])
    return None

def zeny_after(sock, st, cmd):
    chat(sock, cmd)
    z = None
    for pid, p in st.packets(1.5):
        if pid == 0xb1 and struct.unpack_from('<H', p, 2)[0] == 20: z = struct.unpack_from('<I', p, 4)[0]
    return z

try:
    a, st, _, it0, _ = enter("e2etesta")
    z0 = int(sql("SELECT zeny FROM `char` WHERE char_id=150003"))
    za = zeny_after(a.map_sock, st, "@zeny 777")
    check("@zeny works", za == z0 + 777, "%s -> %s" % (z0, za))
    chat(a.map_sock, "@item 501 3"); st.drain(1)
    print("A zeny before", z0, "red potions", it0.get(501, 0))
    a.quit_game(wait=0.3)
    t_out = time.time()
    # B keeps asking for its character list for 20 s (the map-server sends the final save some seconds after the quit): each answer needs the char-server's main loop
    worst = 0.0
    while time.time() - t_out < 20:
        b = rostub.Session("e2etestv", "e2epass1", log=lambda *a: None)
        b.login()
        t0 = time.time()
        b.char_enter()
        worst = max(worst, time.time() - t0)
        b.char_sock.close()
        time.sleep(0.2)
    check("B's character list answers at once while A's save sleeps in the DB", worst < 1.0, "worst %.2f s" % worst)
    a2, st2, _, it1, ta = enter("e2etesta")
    z1 = zeny_after(a2.map_sock, st2, "@zeny 1")
    print("A relog select %.2f s (since logout %.2f s)" % (ta, time.time() - t_out))
    check("A's relog has the new zeny", z1 == z0 + 778, "%s +777 +1 -> %s" % (z0, z1))
    check("A's relog has the 3 new Red Potions", it1.get(501, 0) == it0.get(501, 0) + 3, "%s -> %s" % (it0.get(501, 0), it1.get(501, 0)))
    # 3rd round: account + character variables (0x3004), the variable save sleeping in the DB, instant relog
    rv = int(time.time()) % 100000
    print("   set vars", regs(a2.map_sock, st2, "set#%d" % rv))
    a2.quit_game(wait=0.1)
    a2, st2, _, _, _ = enter("e2etesta")
    got = regs(a2.map_sock, st2, "get")
    check("instant relog has the account + character variables of the save in flight", got == (rv, rv + 1), "%s" % (got,))
    # 4th round: a pet (0x3082), its save sleeping in the DB, instant relog
    chat(a2.map_sock, "@makeegg 1002"); st2.drain(1.5)
    chat(a2.map_sock, "@hatch")
    for pid, p in st2.packets(1.5):
        if pid == 0x1a6 and len(p) >= 6:
            a2.map_sock.sendall(struct.pack("<HH", 0x1a7, struct.unpack_from("<H", p, len(p) - 2)[0]))
    st2.drain(2)
    pet_id = int(sql("SELECT pet_id FROM `char` WHERE char_id=150003") or 0)
    check("a pet is out", pet_id > 0, "pet_id %s" % pet_id)
    pi = 50 + int(time.time()) % 900
    chat(a2.map_sock, "@petfriendly %d" % pi); st2.drain(1.5)
    sql("DROP TRIGGER IF EXISTS csave_slow_pet")
    sql("CREATE TRIGGER csave_slow_pet BEFORE UPDATE ON `pet` FOR EACH ROW IF NEW.intimate <> OLD.intimate THEN SET @csave_d = SLEEP(3); END IF")
    a2.quit_game(wait=0.1)
    LAST_PET[0] = None
    a2, st2, _, _, _ = enter("e2etesta")
    intim = LAST_PET[0]
    check("instant relog has the pet intimacy of the save in flight", intim == pi, "%s -> %s" % (pi, intim))
    # 2nd round: A relogs at once, its final save still sleeping in the DB: the load must wait for it
    chat(a2.map_sock, "@zeny 5"); list(st2.packets(1))
    a2.quit_game(wait=0.1)
    a3, st3, _, _, ta3 = enter("e2etesta")
    z3 = zeny_after(a3.map_sock, st3, "@zeny 1")
    check("A's instant relog has the zeny of the save still in flight", z3 == z1 + 6, "%s +5 +1 -> %s" % (z1, z3))
    z1 = z3
    a3.quit_game(wait=1)
    for k in range(30):
        dbz = int(sql("SELECT zeny FROM `char` WHERE char_id=150003"))
        if dbz == z1: break
        time.sleep(1)
    check("DB zeny after the last logout", dbz == z1, "%s" % dbz)
finally:
    sql("DROP TRIGGER IF EXISTS csave_slow")
    sql("DROP TRIGGER IF EXISTS csave_slow_reg")
    sql("DROP TRIGGER IF EXISTS csave_slow_pet")
time.sleep(2)
out = open(os.path.join(RUN, "char.out"), encoding="latin-1").read()[mark:]
slow = [l for l in out.splitlines() if "slow_loop" in l or "slow_packet" in l]
check("char-server main loop never waited on the DB", not slow, "; ".join(slow[:3]))
fails = [l for l in out.splitlines() if "rolled back" in l or "gave up waiting" in l]
check("no failed / rolled back save", not fails, "; ".join(fails[:3]))
for l in out.splitlines():
    if "csave" in l or "Pet saved" in l or "inter_pet" in l or "Saved char 150003" in l or "slow_save" in l: print("   ", l[:160])
print("ALL OK" if all(res) else "SOME FAILED")
