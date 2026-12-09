#!/usr/bin/env python3
"""airship_mapname_e2e.py <run dir>: the 2nd airship and the Juno airport go out under their REAL map names
(S. 2026-12-09: OpenKore boarded an airship, both airships were sent as 'airplane', the bot got lost).
 1 char-select 0x71 for a char saved on airplane_01 says airplane_01 (not airplane)
 2 @warp airplane_01 -> 0x91 airplane_01
 3 an airplane_01 deck warp (air_2wp01, 254,54) keeps you on airplane_01 (91,67), not on the other airship
 4 @warp y_airport -> 0x91 y_airport (not airport)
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
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run(["bash", SCR + "/e2e/tools/srv.sh", a, run], stdout=subprocess.DEVNULL)
saved = None
try:
    srv("stop")
    saved = sql("SELECT last_map,last_x,last_y FROM `char` WHERE name='E2eTesterA'").split("\t")
    sql("UPDATE `char` SET last_map='airplane_01',last_x=224,last_y=64 WHERE name='E2eTesterA'")
    srv("start")
    L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
    s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login(); _, (k, ch) = s.char_enter()
    cs = s.char_sock; cs.sendall(struct.pack("<HB", 0x66, ch[0][0])); dl = time.time() + 15
    cmd = struct.unpack("<H", rostub._recv_exact(cs, 2, dl))[0]
    body = rostub._recv_exact(cs, 26, dl) if cmd == 0x71 else b""
    m71 = body[4:20].split(b"\0")[0].decode() if body else "0x%04x" % cmd
    check("1 char-select 0x71 sends airplane_01", m71 == "airplane_01.gat", m71)
    s.cid = struct.unpack_from("<I", body, 0)[0]; cs.close(); s.char_sock = None
    s.map_enter(pad13=b"BRK\x05")
    st = Stream(s.map_sock, L); sock = s.map_sock; sock.sendall(struct.pack("<H", 0x7D)); st.drain(2)
    def warps(sec):
        got = []
        for pid, p in st.packets(sec):
            if pid == 0x91:
                got.append((p[2:18].split(b"\0")[0].decode(), struct.unpack_from("<HH", p, 18)))
                sock.sendall(struct.pack("<H", 0x7D))  # LoadEndAck, as a client does after a map change
        return got
    chat(sock, "@warp prontera 150 150"); warps(1.5)
    chat(sock, "@warp airplane_01 224 64"); g = warps(1.5)
    check("2 @warp airplane_01 -> 0x91 airplane_01", g[:1] and g[0] == ("airplane_01.gat", (224, 64)), g)
    chat(sock, "@warp airplane_01 254 54"); g = warps(2.5)
    check("3 deck warp air_2wp01 stays on airplane_01 (91,67)", ("airplane_01.gat", (91, 67)) in g, g)
    chat(sock, "@warp y_airport 143 23"); g = warps(1.5)
    check("4 @warp y_airport -> 0x91 y_airport", g[:1] and g[0][0] == "y_airport.gat", g)
    try: s.quit_game(wait=1)
    except Exception: pass
except Exception:
    import traceback; traceback.print_exc(); ok = False
finally:
    srv("stop")
    if saved and len(saved) == 3:
        sql("UPDATE `char` SET last_map='%s',last_x=%s,last_y=%s WHERE name='E2eTesterA'" % tuple(saved))
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
