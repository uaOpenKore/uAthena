#!/usr/bin/env python3
"""Menu options kept in variables (S. 06.12: Kafra main menu stayed English): string literals of setarray / set X$
lines, split at ':'. Prints the ones missing from lang_ru.txt. --json out.json writes [{"en","f"}]."""
import json, os, re, sys, collections
D = os.path.dirname(os.path.abspath(__file__)); SCR = os.path.dirname(D)
__file__ = os.path.join(SCR, "locscan.py"); exec(open(__file__).read().split("maps=set()")[0])  # files, cwd=tick64
sys.argv_ = sys.argv
__file__ = os.path.join(D, "langq.py"); exec(open(__file__).read().split("cmd=sys.argv[1]")[0])
done = done_keys()
maps = set()
for l in open("conf/maps_athena.conf", encoding="latin-1"):
    m = re.match(r"map:\s*(\S+)", l)
    if m: maps.add(m.group(1).replace(".gat", ""))
LIT = re.compile(r'"((?:[^"\\]|\\.)*)"')
STMT = re.compile(r"^\s*(setarray\s|set\s+[.$@']*[A-Za-z_0-9]+\$)")
out = collections.OrderedDict()
for f in files:
    for l in open(f, encoding="cp1251", errors="replace"):
        if l.lstrip().startswith("//") or not STMT.match(l): continue
        code = l
        for s in LIT.findall(code):
            s = s.replace('\\"', '"')
            for opt in s.split(":"):
                o = opt.strip()
                if not o or not re.search(r"[A-Za-z]{2}", o): continue
                if o in done or opt in done: continue
                if o in maps or re.fullmatch(r"[a-z0-9_@#.$']+", o): continue   # map / var / npc names
                if re.fullmatch(r"[A-Za-z0-9_]+::?[A-Za-z_]+|On[A-Z]\w+|F_\w+|\w+\.(txt|bmp|wav|spr|act|gat)", o): continue
                if re.search(r"[Ѐ-ӿ]", o): continue
                out.setdefault(opt if opt.strip()==opt else o, f)
print(len(out))
if "--json" in sys.argv:
    json.dump([{"en": k, "f": v} for k, v in out.items()], open(sys.argv[sys.argv.index("--json")+1], "w"), ensure_ascii=False, indent=0)
else:
    c = collections.Counter(v for v in out.values())
    for f, n in c.most_common(25): print(n, f)
    for k in list(out)[:60]: print(repr(k), out[k])
