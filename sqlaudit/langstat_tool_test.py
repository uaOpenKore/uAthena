#!/usr/bin/env python3
"""langstat_tool_test.py <uAthena checkout>: tools/langstat.py on a made-up map log (S. 2026-12-11 language stats).
Needs the local GeoIP country database (/usr/share/GeoIP/GeoIP.dat, Debian geoip-database).
 1 a BornRok player (UI es, NPC es) and an old-client player are counted; the country comes from the IP
 2 five accounts on one IP (a family) are one player; six or more are a farm IP, left out of the languages; the uOK210 client is noted
 3 no IP is written to the state file
 4 a second run with the same log changes nothing (the state only grows by new accounts / days)
 5 the "languages to add first" table lists es (UI yes, NPC dict here: no -> **no** unless db has lang_es) and not en"""
import json, os, subprocess, sys, tempfile
src = sys.argv[1]
tool = os.path.join(src, "tools", "langstat.py")
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = lambda name, aid, ip, client: ("[Info]: '%s' logged in. (AID/CID: '%d/%d', Packet Ver: '22', IP: '%s', Client: '%s').\n"
                                    % (name, aid, aid + 1000, ip, client))
S = lambda aid, client, ui, npc: "[Info]: [LANGSTAT] aid=%d cid=%d client=%s ui=%s npc=%s\n" % (aid, aid + 1000, client, ui, npc)
with tempfile.TemporaryDirectory() as d:
    log = os.path.join(d, "uAmap1-20261210-030139.log")
    with open(log, "w") as f:
        f.write(L("Ana", 1, "8.8.8.8", "BornRok 0.0.211.0") + S(1, "BornRok", "es", "es"))
        f.write(L("Ivan", 2, "193.0.0.1", "other") + S(2, "other", "-", "en"))
        for i in range(5):
            f.write(L("Farm%d" % i, 10 + i, "45.79.128.205", "other") + S(10 + i, "other", "-", "en"))
        f.write(L("Bot", 30, "1.1.1.1", "uOK210 r1") + S(30, "uOK210", "en", "en"))
    db = os.path.join(d, "db"); os.mkdir(db); open(os.path.join(db, "lang_ua.txt"), "w").close()
    st = os.path.join(d, "langstat.json")
    run = lambda: subprocess.run([sys.executable, "-I", tool, "--state", st, "--db", db, log], stdout=subprocess.PIPE, text=True).stdout
    out = run()
    state = json.load(open(st)); A = state["accounts"]
    check("1 players counted, countries from GeoIP", "4 players (IPs), 8 accounts" in out and A["1"]["country"] == "US"
          and A["1"]["ui"] == "es" and A["2"]["npc"] == "en", out[:200])
    check("2 farm = one player, uOK210 noted", len({A[str(10 + i)]["who"] for i in range(5)}) == 1 and A["30"]["client"] == "uOK210"
          and A["1"]["who"] != A["10"]["who"])
    raw = open(st).read()
    check("3 no IP in the state file", not any(ip in raw for ip in ("8.8.8.8", "193.0.0.1", "45.79.128.205", "1.1.1.1")))
    out2 = run()
    check("4 the same log twice changes nothing", json.load(open(st)) == state and out2 == out)
    tail = out.split("Languages to add first")[1]
    check("5 es is to add (NPC no), en is not", "| es | 1 | yes | **no** |" in tail and "| en |" not in tail, tail)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
