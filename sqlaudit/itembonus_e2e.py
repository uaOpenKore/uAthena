#!/usr/bin/env python3
"""itembonus_e2e.py <run dir>: the item bonuses the server silently ignored work (S. 2026-12-09: "all items must work";
a scan of item_db found 2 of 159 bonus kinds with no handler).
 1 'bonus bAddItemHealRate,N' (all healing items +N%: Sprint Mail 3, Vital Tree Shoes 5, Assaulter Plate set 10):
   a Rice Ball (itemheal 200) heals 2*B without the Sprint Mail and 2*(B2 + B2*3/100) with it (B2 = B + 2: its VIT+1)
 2 'bonus5 bAutoSpellOnSkill' (Kraken Card, Glorious Cure Wand / Destruction Staff / Shuriken): wearing a +9 Glorious
   Cure Wand logs no 'pc_bonus5: unknown type' (and neither does the Sprint Mail: 'pc_bonus: unknown type')
Env: STAND_PORTS, MYSQL_FROM_CONF as the other tests; the run dir needs the 'e2etesta' GM account."""
import os, re, struct, subprocess, sys, time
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
def cleanup():
    sql("DELETE i FROM inventory i JOIN `char` c USING(char_id) WHERE c.name='E2eTesterA' AND i.nameid IN (564,2387,1641)")
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run(["bash", SCR + "/e2e/tools/srv.sh", a, run], stdout=subprocess.DEVNULL)
try:
    srv("stop"); cleanup()
    sql("UPDATE `char` SET hp=1, vit=1 WHERE name='E2eTesterA'")  # VIT 1: two Rice Balls stay under the max HP
    srv("start")
    out0 = len(open(os.path.join(run, "map.out"), errors="replace").read())
    L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
    s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None); s.login(); _, (k, ch) = s.char_enter(); s.select_char(ch[0][0])
    s.map_enter(pad13=b"BRK\x05")
    st = Stream(s.map_sock, L); sock = s.map_sock; sock.sendall(struct.pack("<H", 0x7D))
    hp, idx = [None], {}
    def watch(sec):
        for pid, p in st.packets(sec):
            if pid == 0xB0 and struct.unpack_from("<H", p, 2)[0] == 5: hp[0] = struct.unpack_from("<I", p, 4)[0]
            if pid == 0xA0: idx[struct.unpack_from("<H", p, 6)[0]] = struct.unpack_from("<H", p, 2)[0]
            if pid == 0xB0 and struct.unpack_from("<H", p, 2)[0] == 6: maxhp[0] = struct.unpack_from("<I", p, 4)[0]
            if pid == 0x13D and struct.unpack_from("<H", p, 2)[0] == 5: healed[0] = struct.unpack_from("<H", p, 4)[0]
            if pid == 0xAA: worn[struct.unpack_from("<H", p, 2)[0]] = p[6]
    maxhp, worn, healed = [None], {}, [None]
    watch(2)
    for cmd in ("@job 4009", "@blvl 99", "@item 564 6", "@item 2387", "@item2 1641 1 1 9 0 0 0 0 0"):  # a High Priest wears both (the Sprint Mail is trans-only)
        chat(sock, cmd); watch(0.6)
    def eat():  # packet_ver 22 useitem: 009f <2 pad> index.W <4 pad> aid.L
        # the HP bar also takes natural regen (one tick per 6 s): the smallest of 3 gains is the Rice Ball alone
        got = []
        for _ in range(3):
            h0 = hp[0]; sock.sendall(struct.pack("<HHHII", 0x9F, 0, idx[564], 0, s.aid)[:14]); watch(1.5); got.append(hp[0] - h0)
        return min(got)
    d1 = eat()
    sock.sendall(struct.pack("<HHH", 0xA9, idx[2387], 16)); watch(1.5)
    d2 = eat()
    B = d1 // 2; B2 = B + 2
    print("heal without / with the Sprint Mail:", d1, d2, "B", B, "hp", hp[0], "/", maxhp[0], "worn", worn)
    check("1 Sprint Mail +3% healing items: Rice Ball 2*(B2 + B2*3/100)", d2 == 2 * (B2 + B2 * 3 // 100) and d2 != 2 * B2, (d1, d2))
    sock.sendall(struct.pack("<HHH", 0xA9, idx[1641], 2)); watch(1.5)
    out = open(os.path.join(run, "map.out"), errors="replace").read()[out0:]
    bad = [l for l in out.splitlines() if "unknown type" in l]
    check("2 Glorious Cure Wand +9 / Sprint Mail: no 'pc_bonus*: unknown type'", not bad, bad[:3])
    for cmd in ("@job 2",):
        chat(sock, cmd); watch(0.4)
    try: s.quit_game(wait=1)
    except Exception: pass
except Exception:
    import traceback; traceback.print_exc(); ok = False
finally:
    srv("stop"); cleanup()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
