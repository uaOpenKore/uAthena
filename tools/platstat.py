#!/usr/bin/env python3
"""platstat.py -- which platforms the players use and how old their clients are (S. 2027-01-02: "keep statistics of the
platforms we are played on, to understand what is critical to update").

    python3 tools/platstat.py --history platforms.tsv log/uAmap1*.log

Read from the map logs: the login line ("... logged in. (AID/CID: .., IP: .., Client: 'BornRok 0.0.N.0')") and what a
BornRok 0.0.773+ tells of itself ("[client] '..' (aid N, ..) BornRok 0.0.N: ver=..;os=..;arch=..;gpu=..").
A person = the accounts that came from one IP (and the IPs one account came from); several people behind one IP count
as one. Without BornRok an IP with more than 5 accounts is a farm and left out, and so are such IPs whose "BornRok" is
older than 0.0.64 (bots with its login mark). The report has no IPs and no names.
--history keeps day / account / IP hash / platform / build across runs: the same log read twice changes nothing."""
import argparse, collections, hashlib, os, re, sys

LOGIN = re.compile(r"' logged in\. \(AID/CID: '(\d+)/\d+', Packet Ver: '\d+', IP: '([\d.]+)'.*?Client: '([^']*)'\)")
INFO = re.compile(r"^\[Info\]: \[client\] '.*' \(aid (\d+), cid \d+\) BornRok 0\.0\.(\d+): ver=[^;]*;os=([^;]*);arch=([^;]*)")
START = re.compile(r"^ua-start: .*\((\d{4}-\d{2}-\d{2}) ")  # a map log's first line: the day it covers (from 03:00)
DATE = re.compile(r"(\d{4})(\d{2})(\d{2})-\d{6}")          # else the date in a rotated log's name
COLOR = re.compile(r"\x1b\[[\d;]*m")
FARM = 5
OLD, OTHER, BOT = "BornRok before 0.0.773 (does not tell)", "uaRO.exe or a bot", "uOK210 (bot)"

def platform(os_name, arch):
    o = os_name.strip()
    if not o:
        return "unknown " + arch
    m = re.match(r"Windows (\d+)", o)
    if m:
        return "Windows %s %s" % (m.group(1), arch)
    for k in ("SteamDeck", "Linux", "Android", "macOS", "iOS", "tvOS"):
        if o.lower().startswith(k.lower()):
            return k + " " + arch
    return o.split(" (")[0] + " " + arch

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("maplogs", nargs="*")
    ap.add_argument("--history")
    ap.add_argument("--days", type=int, default=14, help="how many last days to show")
    a = ap.parse_args()
    rows = {}  # (day, aid, ip hash, platform) -> newest build
    def put(day, aid, ip, plat, build):
        k = (day, aid, ip, plat)
        rows[k] = max(rows.get(k, 0), build)
    if a.history and os.path.exists(a.history):
        for line in open(a.history):
            f = line.rstrip("\n").split("\t")
            if len(f) == 5 and f[0] != "day":
                put(f[0], f[1], f[2], f[3], int(f[4]))
    for p in a.maplogs:
        day, at = "", {}
        for line in open(p, errors="replace"):
            line = COLOR.sub("", line)
            if not day:
                s, d = START.search(line), DATE.search(os.path.basename(p))
                day = s.group(1) if s else ("%s-%s-%s" % d.groups() if d else "?")
            m = LOGIN.search(line)
            if m:
                aid, ip, client = m.groups()
                at[aid] = ip = hashlib.sha256(ip.encode()).hexdigest()[:12]
                b = re.match(r"BornRok 0\.0\.(\d+)", client)
                if client.startswith("uOK210"):
                    put(day, aid, ip, BOT, 0)
                elif not client.startswith("BornRok"):
                    put(day, aid, ip, OTHER, 0)
                elif not b or int(b.group(1)) < 773:
                    put(day, aid, ip, OLD, int(b.group(1)) if b else 0)
                continue
            m = INFO.search(line)
            if m and m.group(1) in at:
                put(day, m.group(1), at[m.group(1)], platform(m.group(3), m.group(4)), int(m.group(2)))
    if a.history:
        with open(a.history, "w") as f:
            f.write("day\taid\tip\tplatform\tbuild\n")
            for k in sorted(rows):
                f.write("\t".join(k) + "\t%d\n" % rows[k])
    days = sorted({k[0] for k in rows if k[0] != "?"})[-a.days:]
    use = {k: b for k, b in rows.items() if k[0] in days}
    if not use:
        sys.exit("no logins in these logs")
    accs = collections.defaultdict(set)
    for _, aid, ip, _ in use:
        accs[ip].add(aid)
    nobrk = {k for k, b in use.items() if k[3] in (OTHER, BOT) or (k[3] == OLD and b == 0)}
    up = {}
    def find(x):
        while up.setdefault(x, x) != x:
            x = up[x]
        return x
    farm = {ip for ip, s in accs.items() if len(s) > FARM}
    for k in use:
        _, aid, ip, _ = k
        if ip not in farm or k not in nobrk:
            up[find("i" + ip)] = find("a" + aid)
    people, byday, build = collections.defaultdict(set), collections.defaultdict(set), collections.defaultdict(dict)
    left = set()
    for (day, aid, ip, plat), b in use.items():
        if ip in farm and (day, aid, ip, plat) in nobrk:
            left.add(aid)
            continue
        who = find("a" + aid)
        people[plat].add(who)
        byday[plat, day].add(who)
        build[plat][who] = max(build[plat].get(who, 0), b)
    brk = set().union(*[s for p, s in people.items() if p not in (OTHER, BOT)])
    top = max(use.values())
    w = sys.stdout.write
    w("People by platform, %s - %s (one person may use several)\n\n" % (days[0], days[-1]))
    w("%-40s %6s %7s  %-21s %s\n" % ("platform", "people", "% BRK", "build: median / oldest", " ".join(d[8:] + "." + d[5:7] for d in days)))
    for p, s in sorted(people.items(), key=lambda kv: (kv[0] in (OTHER, BOT), -len(kv[1]), kv[0])):
        bs = sorted(build[p].values())
        mine = p not in (OTHER, BOT)
        w("%-40s %6d %7s  %-21s %s\n" % (p, len(s), "%.0f%%" % (100.0 * len(s) / max(1, len(brk))) if mine else "-",
          "%d / %d" % (bs[len(bs) // 2], bs[0]) if mine else "-", " ".join("%5d" % len(byday[p, d]) for d in days)))
    w("\nBornRok people: %d, newest build seen: %d. Accounts left out (farms: an IP with over %d of them): %d\n"
      % (len(brk), top, FARM, len(left)))

if __name__ == "__main__":
    main()
