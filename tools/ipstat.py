#!/usr/bin/env python3
"""ipstat.py -- where the players come from, by country (S. 2026-12-11: "statistics by IP: which countries play with
us, to know which languages to add; and from which IPs players come to the login server -- maybe they just cannot
create an account").

    mysql ragnarok -B -e "SELECT time, ip, user, rcode, log FROM loginlog WHERE time > NOW() - INTERVAL 30 DAY" > loginlog.tsv
    mysql ragnarok -B -e "SELECT l.account_id, l.created, l.lastlogin, l.logincount, l.last_ip,
        (SELECT COUNT(*) FROM \`char\` c WHERE c.account_id=l.account_id) chars FROM login l WHERE l.account_id >= 2000000" > accounts.tsv
    python3 tools/ipstat.py --loginlog loginlog.tsv --accounts accounts.tsv log/uAmap1*.log

The country comes from a LOCAL GeoIP file (Debian package geoip-database); the report has no IPs (it may be pasted
into a chat), unless --show-ips (for the server's own terminal). Per country: the IPs that came to the login server,
the ones that logged in, the ones that only failed (and why), the ones that reached a map; the accounts made in the
period and how many of them never made a character; the language of the country and whether the game has it."""
import argparse, collections, os, re, sys

# GeoIP legacy country database (GeoIP.dat): a binary trie, 6-byte records of two 3-byte pointers.
CC = ("-- AP EU AD AE AF AG AI AL AM CW AO AQ AR AS AT AU AW AZ BA BB BD BE BF BG BH BI BJ BM BN BO BR BS BT BV BW BY BZ CA CC CD "
      "CF CG CH CI CK CL CM CN CO CR CU CV CX CY CZ DE DJ DK DM DO DZ EC EE EG EH ER ES ET FI FJ FK FM FO FR SX GA GB GD GE GF GH "
      "GI GL GM GN GP GQ GR GS GT GU GW GY HK HM HN HR HT HU ID IE IL IN IO IQ IR IS IT JM JO JP KE KG KH KI KM KN KP KR KW KY KZ "
      "LA LB LC LI LK LR LS LT LU LV LY MA MC MD MG MH MK ML MM MN MO MP MQ MR MS MT MU MV MW MX MY MZ NA NC NE NF NG NI NL NO NP "
      "NR NU NZ OM PA PE PF PG PH PK PL PM PN PR PS PT PW PY QA RE RO RU RW SA SB SC SD SE SG SH SI SJ SK SL SM SN SO SR ST SV SY "
      "SZ TC TD TF TG TH TJ TK TM TN TO TL TR TT TV TW TZ UA UG UM US UY UZ VA VC VE VG VI VN VU WF WS YE YT RS ZA ZM ME ZW A1 A2 "
      "O1 AX GG IM JE BL MF BQ SS O1").split()
COUNTRY_BEGIN = 16776960

class GeoIP:
    def __init__(self, path):
        self.d = open(path, "rb").read()
    def country(self, ip):
        try:
            n = 0
            for p in ip.split("."):
                n = n * 256 + int(p)
        except ValueError:
            return "??"
        off = 0
        for bit in range(31, -1, -1):
            rec = self.d[off * 6: off * 6 + 6]
            if len(rec) < 6:
                return "??"
            r = rec[3:6] if (n >> bit) & 1 else rec[0:3]
            x = r[0] | r[1] << 8 | r[2] << 16
            if x >= COUNTRY_BEGIN:
                i = x - COUNTRY_BEGIN
                return CC[i] if 0 < i < len(CC) else "??"
            off = x
        return "??"

# The main language of a country (codes as in the server's / BornRok's fixed list; fa tl etc. are not in it yet).
COUNTRY_LANG = {
    "UA": "uk", "RU": "ru", "BY": "be", "KZ": "ru", "MD": "ro", "RO": "ro", "BG": "bg", "MK": "mk", "RS": "sr", "ME": "sr",
    "BA": "sr", "HR": "hr", "SI": "sl", "PL": "pl", "CZ": "cs", "SK": "sk", "HU": "hu", "DE": "de", "AT": "de", "CH": "de",
    "LI": "de", "FR": "fr", "BE": "fr", "LU": "fr", "MC": "fr", "NL": "nl", "IT": "it", "SM": "it", "ES": "es", "PT": "pt",
    "BR": "pt", "AO": "pt", "MZ": "pt", "MX": "es", "AR": "es", "CL": "es", "CO": "es", "PE": "es", "VE": "es", "EC": "es",
    "BO": "es", "PY": "es", "UY": "es", "CR": "es", "PA": "es", "DO": "es", "GT": "es", "HN": "es", "SV": "es", "NI": "es",
    "CU": "es", "PR": "es", "GR": "el", "CY": "el", "TR": "tr", "DK": "da", "SE": "sv", "NO": "nb", "FI": "fi", "EE": "et",
    "LV": "lv", "LT": "lt", "GE": "ka", "AM": "hy", "AZ": "az", "UZ": "uz", "KG": "ru", "TJ": "tg", "TM": "tk",
    "IR": "fa", "AF": "fa", "IL": "he", "SA": "ar", "AE": "ar", "EG": "ar", "IQ": "ar", "JO": "ar", "KW": "ar", "QA": "ar",
    "BH": "ar", "OM": "ar", "YE": "ar", "SY": "ar", "LB": "ar", "LY": "ar", "TN": "ar", "DZ": "ar", "MA": "ar", "SD": "ar",
    "PS": "ar", "IN": "hi", "PK": "ur", "BD": "bn", "LK": "si", "NP": "ne", "TH": "th", "VN": "vi", "ID": "id", "MY": "ms",
    "BN": "ms", "SG": "en", "PH": "fil", "CN": "zh", "TW": "zh_TW", "HK": "zh_TW", "MO": "zh_TW", "JP": "ja", "KR": "ko",
    "MN": "mn", "KH": "km", "LA": "lo", "MM": "my", "KE": "sw", "TZ": "sw", "US": "en", "GB": "en", "IE": "en", "CA": "en",
    "AU": "en", "NZ": "en", "ZA": "en", "NG": "en", "GH": "en", "JM": "en", "TT": "en", "IS": "is", "MT": "en", "AL": "sq",
    "XK": "sq",
}

# BornRok UI languages (assets/texts/*.cfg).
UI_LANGS = set("ar cs da de el en es fa fi fil fr he hi hr hu id it ja ko ms nb nl pl pt ro ru sk sr sv th tr uk vi zh zh_TW".split())
LOGIN = re.compile(r"' logged in\. \(AID/CID: '(\d+)/\d+', Packet Ver: '\d+', IP: '([\d.]+)'")
FARM = 5  # an IP with more accounts than this is a farm: shown, but not counted as players
START = re.compile(r"^ua-start: .*\((\d{4}-\d{2}-\d{2}) ")  # a map log's first line: the day it covers (from 03:00)
DATE = re.compile(r"(\d{4})(\d{2})(\d{2})-\d{6}")          # else the date in a rotated log's name

def ip_str(v):
    """loginlog.ip is an unsigned int; login.last_ip a dotted string."""
    v = v.strip()
    if v.isdigit():
        n = int(v)
        return "%d.%d.%d.%d" % (n >> 24 & 255, n >> 16 & 255, n >> 8 & 255, n & 255)
    return v

def tsv(path):
    with open(path, errors="replace") as f:
        head = f.readline().rstrip("\n").split("\t")
        for line in f:
            yield dict(zip(head, line.rstrip("\n").split("\t")))

def npc_langs(db):
    have = {"en"}
    if os.path.isdir(db):
        for f in os.listdir(db):
            m = re.match(r"lang_(\w+)\.txt$", f)
            if m:
                have.add("uk" if m.group(1) == "ua" else m.group(1))
    return have

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("maplogs", nargs="*")
    ap.add_argument("--loginlog")
    ap.add_argument("--accounts")
    ap.add_argument("--since", default="", help="only accounts created on/after this date (YYYY-MM-DD); default: the loginlog's first day")
    ap.add_argument("--geoip", default="/usr/share/GeoIP/GeoIP.dat")
    ap.add_argument("--db", default="db")
    ap.add_argument("--show-ips", action="store_true")
    ap.add_argument("--history", help="TSV of people per language per day, kept across runs (S. 2026-12-16: "
                    "«статистику по языкам веди»); the days of these map logs are (re)counted, the table printed")
    a = ap.parse_args()
    if not os.path.exists(a.geoip):
        sys.exit("no GeoIP database at %s (apt install geoip-database)" % a.geoip)
    geo = GeoIP(a.geoip)
    cc = {}
    def C(ip):
        if ip not in cc:
            cc[ip] = geo.country(ip)
        return cc[ip]

    tried, ok, why, users = set(), set(), collections.defaultdict(collections.Counter), collections.defaultdict(set)
    first = ""
    if a.loginlog:
        for r in tsv(a.loginlog):
            ip = ip_str(r.get("ip", "0"))
            if ip in ("0.0.0.0", "0", "") or r.get("user") == "lserver":
                continue
            first = first or r.get("time", "")[:10]
            tried.add(ip); users[ip].add(r.get("user", ""))
            if r.get("rcode") == "100":
                ok.add(ip)
            else:
                why[ip][re.sub(r"^login failed : ", "", r.get("log", "")) or "rcode " + r.get("rcode", "?")] += 1
    game = collections.defaultdict(set)
    byday = collections.defaultdict(lambda: collections.defaultdict(set))  # day -> ip -> accounts
    for p in a.maplogs:
        day = ""
        for line in open(p, errors="replace"):
            if not day:
                s = START.search(line)
                m2 = DATE.search(os.path.basename(p))
                day = s.group(1) if s else ("%s-%s-%s" % m2.groups() if m2 else "?")
            m = LOGIN.search(line)
            if m:
                game[m.group(2)].add(m.group(1))
                byday[day][m.group(2)].add(m.group(1))
    since = a.since or first
    new, nochar, accs_ip = collections.Counter(), collections.Counter(), collections.Counter()
    if a.accounts:
        for r in tsv(a.accounts):
            ip = ip_str(r.get("last_ip", ""))
            if ip:
                accs_ip[ip] += 1
            created = r.get("created") or ""
            if since and created[:1].isdigit() and created >= since and ip:  # NULL = made before the column existed
                new[C(ip)] += 1
                if r.get("chars", "0") == "0":
                    nochar[C(ip)] += 1

    ips = tried | set(game)
    row = collections.defaultdict(lambda: collections.Counter())
    fails = collections.defaultdict(collections.Counter)   # country -> reason -> IPs that never got in
    allfail = collections.defaultdict(lambda: collections.defaultdict(lambda: [set(), 0]))  # country -> reason -> [IPs, tries]
    for ip in ips:
        c = C(ip); r = row[c]
        farm = len(game.get(ip, ())) > FARM or len(users.get(ip, ())) > FARM
        r["farm" if farm else "people"] += 1
        if ip in tried: r["login"] += 1
        if ip in ok: r["ok"] += 1
        if ip in game: r["game"] += 1
        for reason, n in why.get(ip, {}).items():
            f = allfail[c][reason]; f[0].add(ip); f[1] += n
        if ip in tried and ip not in ok:
            r["onlyfail"] += 1
            for reason in why[ip]:
                fails[c][reason] += 1
    have_npc = npc_langs(a.db)
    w = sys.stdout.write
    w("# Where the players come from%s\n\n" % (" (login log since %s)" % first if first else ""))
    w("IPs: %d in all, %d came to the login server, %d logged in, %d only failed, %d reached a map\n\n"
      % (len(ips), len(tried), len(tried & ok), len(tried - ok), len(game)))
    w("| country | IPs (people) | IPs >5 accounts | login | logged in | only failed | in game | new accounts | of them no char | language | UI | NPC |\n")
    w("|---|---|---|---|---|---|---|---|---|---|---|---|\n")
    for c, r in sorted(row.items(), key=lambda kv: (-kv[1]["people"], -kv[1]["farm"], kv[0])):
        l = COUNTRY_LANG.get(c, "?")
        w("| %s | %d | %d | %d | %d | %d | %d | %d | %d | %s | %s | %s |\n" % (c, r["people"], r["farm"], r["login"], r["ok"],
          r["onlyfail"], r["game"], new[c], nochar[c], l, "yes" if l in UI_LANGS else "**no**", "yes" if l in have_npc else "**no**"))
    if fails:
        w("\n## Why the IPs that never got in failed (IPs per reason)\n\n")
        for c, f in sorted(fails.items(), key=lambda kv: -sum(kv[1].values())):
            w("- %s: %s\n" % (c, ", ".join("%s %d" % kv for kv in f.most_common())))
    if allfail:
        w("\n## All failed logins (also of IPs that got in with another try / account): reason IPs/tries\n\n")
        for c, f in sorted(allfail.items(), key=lambda kv: -sum(len(v[0]) for v in kv[1].values())):
            w("- %s: %s\n" % (c, ", ".join("%s %d/%d" % (r, len(v[0]), v[1]) for r, v in sorted(f.items(), key=lambda kv: -len(kv[1][0])))))
    need = collections.Counter()
    for c, r in row.items():
        need[COUNTRY_LANG.get(c, "?")] += r["people"]
    w("\n## Languages by people (IPs with more than 5 accounts left out)\n\n| language | people | UI | NPC |\n|---|---|---|---|\n")
    for l, n in need.most_common():
        if n and l != "?":
            w("| %s | %d | %s | %s |\n" % (l, n, "yes" if l in UI_LANGS else "**no**", "yes" if l in have_npc else "**no**"))
    if a.history:
        hist = collections.defaultdict(collections.Counter)  # day -> language -> people
        if os.path.exists(a.history):
            for r in tsv(a.history):
                if r.get("day") not in byday:  # the days of these logs are counted again below
                    hist[r["day"]][r["lang"]] = int(r.get("people", "0"))
        for day, ipacc in byday.items():
            hist[day] = collections.Counter()
            for ip, accs in ipacc.items():
                if len(accs) <= FARM:
                    hist[day][COUNTRY_LANG.get(C(ip), "?")] += 1
        with open(a.history, "w") as f:
            f.write("day\tlang\tpeople\n")
            for day in sorted(hist):
                for l, n in sorted(hist[day].items()):
                    if n and l != "?":
                        f.write("%s\t%s\t%d\n" % (day, l, n))
        days = sorted(d for d in hist if d != "?")[-14:]
        total = collections.Counter()
        for day in days:
            total.update(hist[day])
        # Only the languages the game lacks (UI or NPC), most people first: what to translate next (S. 2026-12-16:
        # «меня интересуют только языки которых у нас нету, эта статистика нужна для приоритизации переводов»)
        w("\n## Languages by day, only those the game lacks (people; IPs with more than 5 accounts left out)\n\n"
          "| language | total | %s | UI | NPC |\n|---|---|%s---|---|\n" % (" | ".join(days), "---|" * len(days)))
        for l, n in total.most_common():
            if l != "?" and n and (l not in UI_LANGS or l not in have_npc):
                w("| %s | %d | %s | %s | %s |\n" % (l, n, " | ".join(str(hist[d][l]) for d in days),
                                                   "yes" if l in UI_LANGS else "**no**", "yes" if l in have_npc else "**no**"))
    if a.show_ips:
        w("\n## IPs that only failed (local use only: do not paste into a chat)\n\n")
        for ip in sorted(tried - ok, key=lambda i: (C(i), i)):
            w("%s %s users=%s %s\n" % (C(ip), ip, ",".join(sorted(users[ip]))[:80], dict(why[ip])))

if __name__ == "__main__":
    main()
