#!/usr/bin/env python3
"""mobcount_e2e.py <run dir>: mobcount() inside the mobs' own death event no longer counts the mob that is dying
(S. 2026-12-09, Yizhac: the Moscovia ship quest 'if (mobcount(...) < 1)' never fired, the NPC did not notice the
kills). The test NPC npc_test/mcprobe.txt spawns 2 Porings in prontera 150,150 with an event; e2etesta kills them.
 1 after the 1st kill the event sees 1 mob left
 2 after the 2nd kill the event sees 0 (the quests' 'mobcount(...) < 1' branch runs)
Env: STAND_PORTS, MYSQL_FROM_CONF as the other tests; the run dir needs the 'e2etesta' GM account."""
import os, re, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/e2e/tools")
import rostub  # noqa: E402
from elemark_e2e import Stream, chat, load_lengths, use_skill  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
if os.environ.get("STAND_PORTS"):
    rostub.LOGIN_PORT, rostub.CHAR_PORT, rostub.MAP_PORT = map(int, os.environ["STAND_PORTS"].split(","))
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run(["bash", SCR + "/e2e/tools/srv.sh", a, run], stdout=subprocess.DEVNULL)
MC = os.path.join(run, "conf", "import", "map_conf.txt")
conf0 = open(MC).read()
try:
    srv("stop")
    subprocess.run(["cp", os.path.join(SP, "npc_test", "mcprobe.txt"), os.path.join(run, "e2e_npc", "mcprobe.txt")])
    open(MC, "a").write("npc: e2e_npc/mcprobe.txt\n")
    srv("start")
    out0 = len(open(os.path.join(run, "map.out"), errors="replace").read())
    L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
    s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login(); _, (k, ch) = s.char_enter(); s.select_char(ch[0][0])
    s.map_enter(pad13=b"BRK\x05")
    st = Stream(s.map_sock, L); sock = s.map_sock; sock.sendall(struct.pack("<H", 0x7D)); st.drain(2)
    for cmd in ("@job 2", "@lvup 80", "@allskill", "@int 99", "@dex 99", "@heal"):  # a Mage: Fire Bolt kills a Poring
        chat(sock, cmd); st.drain(0.4)
    chat(sock, "@warp prontera 150 148"); time.sleep(1)
    for pid, p in st.packets(3):
        if pid == 0x91: sock.sendall(struct.pack("<H", 0x7D))
    msg = b"go\0"
    sock.sendall(struct.pack("<HH", 0x96, 4 + 24 + len(msg)) + b"npc:McProbe".ljust(24, b"\0") + msg)
    mobs = set()
    for pid, p in st.packets(3):
        if pid == 0x7C and struct.unpack_from("<H", p, 20)[0] == 1002:
            mobs.add(struct.unpack_from("<I", p, 2)[0])
    print("porings seen:", len(mobs))
    kills = 0
    for m in sorted(mobs):
        for _ in range(20):
            use_skill(sock, 19, m)  # MG_FIREBOLT lv1
            dead = False
            for pid, p in st.packets(1.0):
                if pid == 0x80 and struct.unpack_from("<I", p, 2)[0] == m: dead = True
            if dead: kills += 1; break
        time.sleep(1)
    print("killed:", kills)
    try: s.quit_game(wait=1)
    except Exception: pass
    time.sleep(1)
    seen = re.findall(r"MCPROBE (\d+)", open(os.path.join(run, "map.out"), errors="replace").read()[out0:])
    check("1 after the 1st kill the event sees 1 mob left", seen[:1] == ["1"], seen)
    check("2 after the 2nd kill the event sees 0", seen[1:2] == ["0"], seen)
finally:
    srv("stop"); open(MC, "w").write(conf0)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
