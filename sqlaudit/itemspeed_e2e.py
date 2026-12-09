#!/usr/bin/env python3
"""itemspeed_e2e.py <run dir>: movement-speed items really speed the wearer up (S. 2026-12-09: "Bloody Axe must give
run speed -- does it work?"). e2etesta (no speed buffs) wears each item; the server's speed (0xb0 type 0) must drop.
 1 Bloody Axe (1363, bonus bSpeedRate,25): 150 -> 112
 2 Sleipnir (2410, bonus bSpeedRate,25): 150 -> 112
 3 both: the rate does not stack (bSpeedRate is the non-stacking kind) -> still 112
Env: STAND_PORTS, MYSQL_FROM_CONF as the other tests; the run dir needs the 'e2etesta' GM account."""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/e2e/tools")
import rostub  # noqa: E402
from elemark_e2e import Stream, chat, load_lengths  # noqa: E402
run = sys.argv[1]
if os.environ.get("STAND_PORTS"):
    rostub.LOGIN_PORT, rostub.CHAR_PORT, rostub.MAP_PORT = map(int, os.environ["STAND_PORTS"].split(","))
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok"]
if os.environ.get("MYSQL_FROM_CONF"):
    c = dict(l.split(":", 1) for l in open(os.path.join(run, "conf", "inter_athena.conf")) if ":" in l and not l.startswith("//"))
    g = lambda k: c[k].strip()
    MYSQL = ["mysql", "--no-defaults", "-h" + g("login_server_ip"), "-P" + g("login_server_port"), "-u" + g("login_server_id"),
             "-p" + g("login_server_pw"), g("login_server_db")]
def sql(q): return subprocess.run(MYSQL + ["-N", "-B", "-e", q], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True).stdout.strip()
ITEMS = (1363, 2410)
def cleanup():
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='E2eTesterA' AND i.nameid IN (1363,2410)")
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run(["bash", SCR + "/e2e/tools/srv.sh", a, run], stdout=subprocess.DEVNULL)
try:
    srv("stop"); cleanup(); srv("start")
    L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
    s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login(); _, (k, ch) = s.char_enter(); s.select_char(ch[0][0])
    s.map_enter(pad13=b"BRK\x05")
    st = Stream(s.map_sock, L); sock = s.map_sock; sock.sendall(struct.pack("<H", 0x7D)); st.drain(2)
    speed = [None]
    def watch(sec):
        for pid, p in st.packets(sec):
            if pid == 0xB0 and struct.unpack_from("<H", p, 2)[0] == 0: speed[0] = struct.unpack_from("<I", p, 4)[0]
            if pid == 0xA0: idx[struct.unpack_from("<H", p, 6)[0]] = struct.unpack_from("<H", p, 2)[0]
    idx = {}
    for cmd in ("@job 7", "@blvl 99", "@str 99", "@dispel", "@speed 150"):  # a Knight can wear both; no speed buffs
        chat(sock, cmd); watch(0.6)
    for it in ITEMS:
        chat(sock, "@item %d" % it); watch(0.6)
    base = speed[0]
    print("items", idx, "base speed", base)
    def wear(it, pos):
        sock.sendall(struct.pack("<HHH", 0xA9, idx[it], pos)); watch(1.5); return speed[0]
    def off(it):
        sock.sendall(struct.pack("<HH", 0xAB, idx[it])); watch(1.5); return speed[0]
    v = wear(1363, 34)
    check("1 Bloody Axe: 150 -> 112", base == 150 and v == 112, (base, v))
    v2 = wear(2410, 64)
    check("3 both: no stacking, still 112", v2 == 112, v2)
    off(1363); v3 = speed[0]
    check("2 Sleipnir alone: 112", v3 == 112, v3)
    off(2410)
    try: s.quit_game(wait=1)
    except Exception: pass
except Exception:
    import traceback; traceback.print_exc(); ok = False
finally:
    srv("stop"); cleanup()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
