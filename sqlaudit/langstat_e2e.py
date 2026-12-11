#!/usr/bin/env python3
"""langstat_e2e.py <run dir>: the map-server logs one [LANGSTAT] line per login with the client, its UI language
and the chosen NPC language (S. 2026-12-11: "keep player stats, we need to know which languages to add first").
tools/langstat.py joins it with the login line's IP (local GeoIP only: no IP ever leaves the server).
 1 BornRok with UI German (map login byte 8 = 7, BRK capability bit 1) and #lang 11 (French):
   "[LANGSTAT] aid=<aid> cid=<cid> client=BornRok ui=de npc=fr"
 2 the original client (no BRK mark), no #lang: "client=other ui=- npc=en"
Env: STAND_PORTS, MYSQL_FROM_CONF as the other tests; the run dir needs the 'e2etesta' account."""
import os, re, socket, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/e2e/tools")
import rostub  # noqa: E402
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

def enter(ui_lang, mark):
    """Log e2etesta in up to the map; byte 8 = ui_lang, bytes 13-16 = mark. Returns (aid, cid)."""
    s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login(); _, (k, ch) = s.char_enter()
    cs = s.char_sock; cs.sendall(struct.pack("<HB", 0x66, ch[0][0])); dl = time.time() + 15
    cmd = struct.unpack("<H", rostub._recv_exact(cs, 2, dl))[0]
    body = rostub._recv_exact(cs, 26, dl) if cmd == 0x71 else b""
    cid = struct.unpack_from("<I", body, 0)[0]; cs.close()
    m = socket.create_connection((rostub.HOST, rostub.MAP_PORT), timeout=15)
    m.sendall(struct.pack("<H", 0x9b) + b"\x39\x33" + struct.pack("<I", s.aid) + bytes([ui_lang]) + struct.pack("<I", cid)
              + mark + struct.pack("<I", s.lid1) + struct.pack("<I", int(time.time() * 1000) & 0xFFFFFFFF) + bytes([s.sex or 0]))
    rostub._recv_exact(m, 4, time.time() + 15)
    m.sendall(struct.pack("<H", 0x7d)); time.sleep(3)
    m.sendall(struct.pack("<H", 0x18a) + b"\0\0"); time.sleep(1); m.close(); time.sleep(2)
    return s.aid, cid

def langstat(aid):
    return re.findall(r"\[LANGSTAT\] aid=%d .*" % aid, open(os.path.join(run, "map.out"), errors="replace").read())

U = "e2etesta"
try:
    srv("stop")
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s' AND r.str IN ('#lang','#gl_lang','#gl_ru')" % U)
    aid = sql("SELECT account_id FROM login WHERE userid='%s'" % U)
    sql("INSERT INTO global_reg_value (char_id, str, value, type, account_id) VALUES (0,'#lang','11',2,%s)" % aid)
    srv("start")
    aid, cid = enter(7, b"BRK\x02")
    got = langstat(aid)
    check("1 BornRok ui=de npc=fr", got[-1:] == ["[LANGSTAT] aid=%d cid=%d client=BornRok ui=de npc=fr" % (aid, cid)], got)
    sql("DELETE FROM global_reg_value WHERE account_id=%d AND str='#lang'" % aid)
    srv("stop"); srv("start")
    aid, cid = enter(0x65, b"\x37\x33\x36\x64")
    got = langstat(aid)
    check("2 original client ui=- npc=en", got[-1:] == ["[LANGSTAT] aid=%d cid=%d client=other ui=- npc=en" % (aid, cid)], got)
except Exception:
    import traceback; traceback.print_exc(); ok = False
finally:
    srv("stop")
    sql("DELETE r FROM global_reg_value r JOIN login l ON r.account_id=l.account_id WHERE l.userid='%s' AND r.str='#lang'" % U)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
