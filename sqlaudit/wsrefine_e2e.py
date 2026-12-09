#!/usr/bin/env python3
"""wsrefine_e2e.py <run dir>: the Whitesmith's Weapon Refine refines like the blacksmith NPC (S. 2026-12-09):
up to +20, the NPC chance + the skill's job-level bonus, ore of the weapon level, above +10 also 1 Bradium.
e2etesta becomes a Whitesmith with Knives (1201, weapon lv 1 -> Phracon) at +5 and +10.
 1 the skill's list offers the +10 Knife (the old skill stopped at its level, +10)
 2 refining the +10 Knife: a refine result comes (not a skill failure), 1 Phracon + 1 Bradium taken
 3 the +5 Knife (safe to +7) always succeeds -> +6, 1 Phracon, no Bradium
Env: STAND_PORTS, MYSQL_FROM_CONF as the other tests; the run dir needs the 'e2etesta' GM account."""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/e2e/tools")
import rostub  # noqa: E402
from elemark_e2e import Stream, chat, load_lengths  # noqa: E402
run = sys.argv[1]
if os.environ.get("STAND_PORTS"):
    rostub.LOGIN_PORT, rostub.CHAR_PORT, rostub.MAP_PORT = map(int, os.environ["STAND_PORTS"].split(","))
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok"]
if os.environ.get("MYSQL_FROM_CONF"):
    c = dict(l.split(":", 1) for l in open(os.path.join(run, "conf", "inter_athena.conf")) if ":" in l and not l.startswith("//"))
    g = lambda k: c[k].strip()
    MYSQL = ["mysql", "--no-defaults", "-h" + g("login_server_ip"), "-P" + g("login_server_port"), "-u" + g("login_server_id"),
             "-p" + g("login_server_pw"), g("login_server_db")]
def sql(q): return subprocess.run(MYSQL + ["-N", "-B", "-e", q], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True).stdout.strip()
def cleanup():  # the test's Knives / Phracon / Bradium off e2etesta (they piled up run after run)
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='E2eTesterA' AND i.nameid IN (1201,1010,6224)")
def srv(a): subprocess.run(["bash", SCR + "/e2e/tools/srv.sh", a, run], stdout=subprocess.DEVNULL)
WS_WEAPONREFINE = 477

def cast(sock, aid):  # self skill: 0x72 ServerType 8 layout (see elemark_e2e.use_skill), level 1
    sock.sendall(struct.pack("<H", 0x72) + b"\0" * 4 + struct.pack("<H", 1) + b"\0" * 2
                 + struct.pack("<H", WS_WEAPONREFINE) + b"\0" * 9 + struct.pack("<I", aid))

try:
    srv("stop"); cleanup(); srv("start")
    L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
    s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login(); _, (k, ch) = s.char_enter(); s.select_char(ch[0][0])
    s.map_enter(pad13=b"BRK\x05")
    st = Stream(s.map_sock, L); sock = s.map_sock; sock.sendall(struct.pack("<H", 0x7D)); st.drain(2)
    for cmd in ("@job 4011", "@allskill", "@sp 9999", "@heal"):
        chat(sock, cmd); st.drain(0.6)
    inv = {}  # CLIENT inventory index (server index + 2, as every packet here carries it) -> nameid
    def track(pk):
        for pid, p in pk:
            if pid == 0xA0: inv[struct.unpack_from("<H", p, 2)[0]] = struct.unpack_from("<H", p, 6)[0]
        return pk
    for cmd in ("@item2 1201 1 1 10 0 0 0 0 0", "@item2 1201 1 1 5 0 0 0 0 0", "@item 1010 5", "@item 6224 5"):
        chat(sock, cmd); track(list(st.packets(0.6)))
    knives = sorted(i for i, n in inv.items() if n == 1201)
    ore = [i for i, n in inv.items() if n == 1010]; brad = [i for i, n in inv.items() if n == 6224]
    print("knives", knives, "ore", ore, "bradium", brad)
    k10, k5 = knives[0], knives[1]  # added in that order

    def refine(idx):
        cast(sock, s.aid)
        offered = []
        for pid, p in st.packets(1.5):
            if pid == 0x221:
                offered = [struct.unpack_from("<H", p, 4 + c * 13)[0] for c in range((len(p) - 4) // 13)]
        if idx not in offered: return offered, None, []
        sock.sendall(struct.pack("<HI", 0x222, idx))
        res, dels = None, []
        for pid, p in st.packets(2):
            if pid == 0x188: res = struct.unpack_from("<HHH", p, 2)  # fail, index, refine
            if pid == 0xAF: dels.append(struct.unpack_from("<HH", p, 2))
            if pid == 0x110: res = ("skillfail",)
        return offered, res, dels

    offered, res, dels = refine(k10)
    check("1 the skill's list offers the +10 Knife", k10 in offered, offered)
    taken = sorted(i for i, a in dels if i != k10)
    check("2 +10 Knife: a refine result, 1 Phracon + 1 Bradium taken", res is not None and res[0] != "skillfail"
          and ore and brad and taken == sorted([ore[0], brad[0]]), (res, dels))
    st.drain(2)
    offered, res, dels = refine(k5)
    if res is None: st.drain(2); offered, res, dels = refine(k5)  # the skill's after-cast delay
    check("3 +5 Knife: safe -> +6, 1 Phracon, no Bradium", res == (0, k5, 6) and [i for i, a in dels if i != k5] == ore[:1],
          (offered, res, dels))
    for cmd in ("@job 2",):
        chat(sock, cmd); st.drain(0.4)
    try: s.quit_game(wait=1)
    except Exception: pass
except BaseException:
    import traceback; traceback.print_exc(); ok = False
finally:
    srv("stop"); cleanup()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
