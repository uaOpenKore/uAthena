#!/usr/bin/env python3
"""csave_fail_e2e.py <run-dir> <PacketTable.cpp>: a save that fails on the save lane (the DB refuses it) is kept
and retried, like before the lane: the char logs out while a trigger makes every zeny UPDATE fail. While the save
keeps failing the character is not loaded (select gets no answer, as before: the old row would be played); after
the trigger is gone the retry timer (10 s) writes it and the relog has the data."""
import os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths
RUN, L = sys.argv[1], load_lengths(sys.argv[2])
def sql(q):
    return subprocess.run(["mysql", "-N", "-B", "ragnarok"], input="DELIMITER //\n" + q + "//\n", stdout=subprocess.PIPE, text=True).stdout.strip()
def enter():
    s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None)
    for k in range(15):
        try: s.login(); break
        except RuntimeError: time.sleep(1)
    _, (k, c) = s.char_enter(); s.select_char(c[0][0]); s.map_enter()
    st = Stream(s.map_sock, L); s.map_sock.sendall(struct.pack('<H', 0x7D)); st.drain(2)
    return s, st
def zeny_after(s, st, cmd):
    chat(s.map_sock, cmd); z = None
    for pid, p in st.packets(1.5):
        if pid == 0xb1 and struct.unpack_from('<H', p, 2)[0] == 20: z = struct.unpack_from('<I', p, 4)[0]
    return z
res = []
def check(n, c, d=""):
    res.append(c); print("%s  %s  %s" % ("ok  " if c else "FAIL", n, "" if c else d), flush=True)
mark = os.path.getsize(os.path.join(RUN, "char.out"))
sql("DROP TRIGGER IF EXISTS csave_fail")
try:
    s, st = enter()
    z0 = int(sql("SELECT zeny FROM `char` WHERE char_id=150003"))
    sql("CREATE TRIGGER csave_fail BEFORE UPDATE ON `char` FOR EACH ROW IF NEW.zeny <> OLD.zeny THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='csave test'; END IF")
    zeny_after(s, st, "@zeny 11")
    s.quit_game(wait=0.3)
    time.sleep(3)
    check("the failed save left the DB untouched", int(sql("SELECT zeny FROM `char` WHERE char_id=150003")) == z0)
    try:
        enter(); loaded = True
    except Exception:
        loaded = False
    check("no load of the old row while its save still fails", not loaded)
    sql("DROP TRIGGER IF EXISTS csave_fail")
    for _ in range(40):
        if int(sql("SELECT zeny FROM `char` WHERE char_id=150003")) == z0 + 11: break
        time.sleep(1)
    check("once the DB takes it, the save is written", int(sql("SELECT zeny FROM `char` WHERE char_id=150003")) == z0 + 11)
    s, st = enter()
    z1 = zeny_after(s, st, "@zeny 1")
    check("relog has the data of the once failed save", z1 == z0 + 12, "%s -> %s" % (z0, z1))
    s.quit_game(wait=0.3)
finally:
    sql("DROP TRIGGER IF EXISTS csave_fail")
out = open(os.path.join(RUN, "char.out"), encoding="latin-1").read()[mark:]
check("the failure was logged", "csave test" in out)
print("ALL OK" if all(res) else "SOME FAILED")
