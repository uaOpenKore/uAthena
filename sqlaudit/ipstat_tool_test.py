#!/usr/bin/env python3
"""ipstat_tool_test.py <uAthena checkout>: tools/ipstat.py on a made-up loginlog / accounts / map log (S. 2026-12-11:
"statistics by IP: which countries play with us ... and from which IPs players come to the login server").
Needs the local GeoIP country database (/usr/share/GeoIP/GeoIP.dat, Debian geoip-database).
 1 the US IP logs in and reaches the map; the second IP (another country) only fails ("Unregistered ID")
 2 the failure reasons are counted per country
 3 new accounts since the loginlog's first day (created NULL = old, not new), and how many have no character
 4 six accounts on one IP on the map = a farm IP, not people
 5 the report has no IP unless --show-ips
 6 Iran: BornRok has a Persian UI since 0.0.212 (fa), so its row says UI yes
 7 --history (S. 2026-12-16 «статистику по языкам веди»): people per language per day (the day a map log starts),
   kept in a TSV across runs (a day's rows replaced when run again), shown as a language x day table; farms left out,
   no IPs in the file; the table lists only the languages the game lacks (UI or NPC), most people first, with a
   total (S. 2026-12-16: «меня интересуют только языки которых у нас нету ... для приоритизации переводов»)"""
import os, subprocess, sys, tempfile
tool = os.path.join(sys.argv[1], "tools", "ipstat.py")
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
ipn = lambda s: str(int.from_bytes(bytes(map(int, s.split("."))), "big"))
with tempfile.TemporaryDirectory() as d:
    ll, ac, mp = (os.path.join(d, f) for f in ("loginlog.tsv", "accounts.tsv", "uAmap1.log"))
    open(ll, "w").write("time\tip\tuser\trcode\tlog\n"
        "2026-12-01 10:00:00\t0\tlserver\t100\tlogin server started\n"
        "2026-12-01 10:01:00\t%s\tana\t100\tlogin ok\n" % ipn("8.8.8.8") +
        "2026-12-01 10:02:00\t%s\tivan\t0\tlogin failed : Unregistered ID.\n" % ipn("193.0.0.1") +
        "2026-12-01 10:03:00\t%s\tivan\t1\tlogin failed : Incorrect Password.\n" % ipn("193.0.0.1"))
    open(ac, "w").write("account_id\tcreated\tlastlogin\tlogincount\tlast_ip\tchars\n"
        "2000001\t2026-12-01 10:01:00\t2026-12-01 10:01:00\t1\t8.8.8.8\t1\n"
        "2000002\t2026-12-01 10:05:00\t2026-12-01 10:05:00\t1\t8.8.8.8\t0\n"
        "2000004\tNULL\t2026-11-01 10:05:00\t1\t8.8.8.8\t0\n"
        "2000003\t2026-11-01 10:05:00\t2026-11-01 10:05:00\t1\t8.8.8.8\t0\n")
    open(mp, "w").write("[Info]: 'Ana' logged in. (AID/CID: '2000001/1', Packet Ver: '22', IP: '8.8.8.8', Client: 'other').\n" +
        "[Info]: 'Dara' logged in. (AID/CID: '2000200/1', Packet Ver: '22', IP: '5.160.0.1', Client: 'other').\n" +
        "".join("[Info]: 'F%d' logged in. (AID/CID: '%d/1', Packet Ver: '22', IP: '77.88.8.8', Client: 'other').\n" % (i, 2000100 + i) for i in range(6)))
    run = lambda *x: subprocess.run([sys.executable, "-I", tool, "--loginlog", ll, "--accounts", ac, "--db", d, mp] + list(x),
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    p = run(); out = p.stdout
    us = [l for l in out.splitlines() if l.startswith("| US |")]
    c2 = subprocess.run([sys.executable, "-I", "-c", "import sys; sys.path.insert(0, %r); import ipstat; print(ipstat.GeoIP('/usr/share/GeoIP/GeoIP.dat').country('193.0.0.1'))" % os.path.dirname(tool)],
                        stdout=subprocess.PIPE, text=True).stdout.strip()
    other = [l for l in out.splitlines() if l.startswith("| %s |" % c2)]
    check("1 US logs in + reaches map; other IP only fails", us[:1] == ["| US | 1 | 0 | 1 | 1 | 0 | 1 | 2 | 1 | en | yes | yes |"]
          and other and "| 1 | 0 | 1 | 0 | 1 | 0 |" in other[0], (us, other, p.stderr[-300:]))
    check("2 reasons per country", "- %s: Unregistered ID. 1, Incorrect Password. 1" % c2 in out, out[-400:])
    check("3 new accounts since the first day, 1 without a char", us and "| 2 | 1 |" in us[0])
    farm = [l for l in out.splitlines() if l.startswith("| RU | 0 | 1 | 0 | 0 | 0 | 1 | 0 | 0 |")]
    check("4 six accounts on one IP = farm IP", len(farm) == 1, out)
    check("5 no IP without --show-ips", not any(ip in out for ip in ("8.8.8.8", "193.0.0.1", "77.88.8.8"))
          and "193.0.0.1" in run("--show-ips").stdout)
    ir = [l for l in out.splitlines() if l.startswith("| IR |")]
    check("6 Iran: Persian UI exists", ir and ir[0].endswith("| fa | yes | **no** |"), ir)
    # 7: two daily map logs; day 2 also run again (its rows replaced, not doubled); the file keeps day 1 from run 1
    d1, d2, hist = (os.path.join(d, f) for f in ("uAmap1-a.log", "uAmap1-b.log", "langstat.tsv"))
    start = "ua-start: map#1 launch (cores=all conf=conf) -> /opt/uathena/log/uAmap1.log (%s 03:01:48)\n"
    li = "[Info]: '%s' logged in. (AID/CID: '%d/1', Packet Ver: '22', IP: '%s', Client: 'other').\n"
    open(d1, "w").write(start % "2026-12-14" + li % ("Ana", 2000001, "8.8.8.8") + li % ("Dara", 2000200, "5.160.0.1"))
    open(d2, "w").write(start % "2026-12-15" + li % ("Ana", 2000001, "8.8.8.8") + li % ("Bob", 2000002, "8.8.4.4") +
                        "".join(li % ("F%d" % i, 2000100 + i, "77.88.8.8") for i in range(6)))
    h = lambda *logs: subprocess.run([sys.executable, "-I", tool, "--db", d, "--history", hist] + list(logs),
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    h(d1, d2); p7 = h(d2)
    rows = sorted(l.split("\t") for l in open(hist).read().splitlines()[1:]) if os.path.exists(hist) else []
    want = [["2026-12-14", "en", "1"], ["2026-12-14", "fa", "1"], ["2026-12-15", "en", "2"]]
    day = p7.stdout.split("## Languages by day")[-1].splitlines()
    tbl = [l for l in day if l.startswith("| en |") or l.startswith("| fa |")]
    check("7 language history per day, a rerun replaces the day, farms out, no IPs",
          rows == want and tbl == ["| fa | 1 | 1 | 0 | yes | **no** |"] and "| total | 2026-12-14 | 2026-12-15 |" in p7.stdout
          and not any(ip in open(hist).read() for ip in ("8.8.8.8", "77.88.8.8")), (rows, tbl, p7.stdout[-500:], p7.stderr[-300:]))
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
