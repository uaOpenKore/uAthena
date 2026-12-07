#!/usr/bin/env python3
"""csave_shutdown_e2e.py <run-dir> <PacketTable.cpp>: a char-server stopped (SIGINT) while saves are still queued on
the save lane writes them before it exits, cleanly (07.12: the first build crashed here - a done() handler ran
after char_pending_db was destroyed). Needs srv.sh-started servers; stops the char-server itself."""
import os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths
RUN, L = sys.argv[1], load_lengths(sys.argv[2])
def sql(q):
    return subprocess.run(["mysql", "-N", "-B", "ragnarok"], input="DELIMITER //\n" + q + "//\n", stdout=subprocess.PIPE, text=True).stdout.strip()
sql("DROP TRIGGER IF EXISTS csave_slow")
sql("CREATE TRIGGER csave_slow BEFORE UPDATE ON `char` FOR EACH ROW IF NEW.zeny <> OLD.zeny THEN SET @csave_d = SLEEP(3); END IF")
ok = True
try:
    s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login()
    _, (k, c) = s.char_enter(); s.select_char(c[0][0]); s.map_enter()
    st = Stream(s.map_sock, L); s.map_sock.sendall(struct.pack('<H', 0x7D)); st.drain(2)
    z0 = int(sql("SELECT zeny FROM `char` WHERE char_id=150003"))
    chat(s.map_sock, "@zeny 3"); st.drain(1)
    chat(s.map_sock, "@save"); st.drain(0.5)
    s.quit_game(wait=0.3)
    time.sleep(1)
    pids = [p for p in subprocess.run(["pgrep", "-f", r"^\./char-server_sql"], stdout=subprocess.PIPE, text=True).stdout.split()
            if os.path.realpath("/proc/%s/cwd" % p) == os.path.realpath(RUN)]
    mark = os.path.getsize(os.path.join(RUN, "char.out"))
    for p in pids: os.kill(int(p), 2)
    for _ in range(40):
        if not any(os.path.exists("/proc/%s" % p) for p in pids): break
        time.sleep(0.5)
    alive = any(os.path.exists("/proc/%s" % p) for p in pids)
    z = int(sql("SELECT zeny FROM `char` WHERE char_id=150003"))
    out = open(os.path.join(RUN, "char.out"), encoding="latin-1").read()[mark:]
finally:
    sql("DROP TRIGGER IF EXISTS csave_slow")
for name, cond, info in (("char-server stopped", not alive, ""),
                         ("the queued save reached the DB", z == z0 + 3, "%d -> %d" % (z0, z)),
                         ("clean exit (ok! all done)", "ok! all done" in out, out[-300:])):
    print("%s  %s  %s" % ("ok  " if cond else "FAIL", name, "" if cond else info)); ok = ok and cond
print("ALL OK" if ok else "SOME FAILED")
