#!/usr/bin/env python3
"""langstat.py -- which languages the players need (S. 2026-12-11: "keep player stats, we need to know which
languages to add first").

    python3 tools/langstat.py [--state log/langstat.json] [--geoip /usr/share/GeoIP/GeoIP.dat] [--db db] log/uAmap1*.log

Reads the map-server logs: the login line ("'Name' logged in. (AID/CID: ..., IP: ..., Client: ...)") and the
[LANGSTAT] line (client, BornRok UI language, chosen NPC language). The country comes from a LOCAL GeoIP file
(Debian package geoip-database); no IP is sent anywhere and none is kept: the state file holds per account only the
country, the client, the languages, the days seen and a salted hash of its last IP (the salt is random, made once
and kept in the state file), so that a household / farm with many accounts on one IP counts as one player.
Each run adds the given logs to the state file, so the statistics keep growing after the logs rotate.
Prints a Markdown report: players by country, by UI / NPC language, and the languages to add first."""
import argparse, collections, hashlib, json, os, re, secrets, sys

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
FARM = 5  # an IP with more accounts than this is counted, but as a farm: its language does not decide anything
UI_LANGS = set("ar cs da de el en es fi fr he hi hr hu id it ja ko ms nb nl pl pt ro ru sk sr sv th tr uk vi zh zh_TW".split())

LOGIN = re.compile(r"(?:\[(\d{4}-\d\d-\d\d)[^\]]*\])?.*?'([^']*)' logged in\. \(AID/CID: '(\d+)/(\d+)', Packet Ver: '\d+', "
                   r"IP: '([\d.]+)'.*?Client: '([^']*)'")
STAT = re.compile(r"\[LANGSTAT\] aid=(\d+) cid=\d+ client=(\S+) ui=(\S+) npc=(\S+)")
DAY = re.compile(r"(\d{8})-\d{6}\.log$")

def npc_langs(db):
    have = set()
    if os.path.isdir(db):
        for f in os.listdir(db):
            m = re.match(r"lang_(\w+)\.txt$", f)
            if m:
                have.add("uk" if m.group(1) == "ua" else m.group(1))
    return have | {"en"}

def read_logs(paths, geo):
    """-> {aid: {country, client, ui, npc, ip, days}} for these logs (the IP only in memory)."""
    seen = {}
    for path in paths:
        m = DAY.search(os.path.basename(path))
        day = m.group(1) if m else ""
        for line in open(path, errors="replace"):
            m = LOGIN.search(line)
            if m:
                aid, ip, client = m.group(3), m.group(5), m.group(6)
                a = seen.setdefault(aid, {"days": set()})
                a["country"] = geo.country(ip)
                a["ip"] = ip  # hashed before it is kept
                a["client"] = "BornRok" if client.startswith("BornRok") else "uOK210" if client.startswith("uOK") else "other"
                if day:
                    a["days"].add(day)
                continue
            m = STAT.search(line)
            if m:
                a = seen.setdefault(m.group(1), {"days": set()})
                a["client"], a["ui"], a["npc"] = m.group(2), m.group(3), m.group(4)
    return seen

def merge(state, seen):
    salt = state.setdefault("_salt", secrets.token_hex(16))
    acc = state.setdefault("accounts", {})
    for aid, a in seen.items():
        s = acc.setdefault(aid, {"days": []})
        for k in ("country", "client", "ui", "npc"):
            if k in a:
                s[k] = a[k]
        if "ip" in a:
            s["who"] = hashlib.sha256((salt + a["ip"]).encode()).hexdigest()[:12]
        s["days"] = sorted(set(s["days"]) | a["days"])
    return state

def report(state, have_npc, out):
    """A player = one IP (its hash): a farm or a family with many accounts counts once. Its country is the one most of
    its accounts were seen from; its UI / NPC language the one most of its accounts use (accounts with no [LANGSTAT]
    line yet, from logs before it, have none)."""
    acc = state.get("accounts", {})
    people = collections.defaultdict(list)
    for v in acc.values():
        people[v.get("who", "?")].append(v)
    def most(vs, k, skip=()):
        c = collections.Counter(v[k] for v in vs if v.get(k) not in (None,) + tuple(skip))
        return c.most_common(1)[0][0] if c else None
    P = [{"country": most(vs, "country") or "??", "ui": most(vs, "ui", ("-",)), "npc": most(vs, "npc"),
          "client": most(vs, "client"), "accounts": len(vs)} for vs in people.values()]
    w = out.write
    w("# Players' languages\n\n%d players (IPs), %d accounts; %d of the accounts with the language line (logs since it)\n\n"
      % (len(P), len(acc), sum(1 for v in acc.values() if "npc" in v)))
    by = collections.defaultdict(lambda: [0, 0, 0])
    for p in P:
        b = by[p["country"]]; b[2 if p["accounts"] > FARM else 0] += 1; b[1] += p["accounts"]
    w("## Players by country\n\nfarm IPs = more than %d accounts on one IP; they are left out of the languages below\n\n"
      "| country | players | farm IPs | accounts | language | UI | NPC |\n|---|---|---|---|---|---|---|\n" % FARM)
    for c, (n, na, nf) in sorted(by.items(), key=lambda kv: (-kv[1][0], -kv[1][2], kv[0])):
        l = COUNTRY_LANG.get(c, "?")
        w("| %s | %d | %d | %d | %s | %s | %s |\n" % (c, n, nf, na, l, "yes" if l in UI_LANGS else "no", "yes" if l in have_npc else "no"))
    P = [p for p in P if p["accounts"] <= FARM]
    for title, key in (("BornRok UI language", "ui"), ("chosen NPC language", "npc"), ("client", "client")):
        cnt = collections.Counter(p[key] for p in P if p[key])
        w("\n## %s (players)\n\n" % title + (", ".join("%s %d" % kv for kv in cnt.most_common()) or "-") + "\n")
    # Demand: a player counts once, for the UI language it picked when that is not English (someone who switched
    # BornRok to Spanish wants Spanish wherever they live), else for the language of its country.
    need = collections.Counter()
    for p in P:
        need[p["ui"] if p["ui"] not in (None, "en") else COUNTRY_LANG.get(p["country"], "?")] += 1
    w("\n## Languages to add first (players per language with no translation yet)\n\n| language | players | UI | NPC |\n|---|---|---|---|\n")
    for l, n in need.most_common():
        if l in ("en", "?") or (l in UI_LANGS and l in have_npc):
            continue
        w("| %s | %d | %s | %s |\n" % (l, n, "yes" if l in UI_LANGS else "**no**", "yes" if l in have_npc else "**no**"))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("logs", nargs="*")
    ap.add_argument("--state", default="log/langstat.json")
    ap.add_argument("--geoip", default="/usr/share/GeoIP/GeoIP.dat")
    ap.add_argument("--db", default="db")
    ap.add_argument("--out", default="-")
    a = ap.parse_args()
    state = json.load(open(a.state)) if os.path.exists(a.state) else {}
    if a.logs:
        if not os.path.exists(a.geoip):
            sys.exit("no GeoIP database at %s (apt install geoip-database)" % a.geoip)
        merge(state, read_logs(a.logs, GeoIP(a.geoip)))
        tmp = a.state + ".tmp"
        json.dump(state, open(tmp, "w"), indent=0, sort_keys=True)
        os.replace(tmp, a.state)
    out = sys.stdout if a.out == "-" else open(a.out, "w")
    report(state, npc_langs(a.db), out)

if __name__ == "__main__":
    main()
