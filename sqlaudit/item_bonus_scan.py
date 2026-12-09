import re, sys, collections
root = sys.argv[1]
src = open(root + "/src/map/pc.c", encoding="latin-1").read()
const = {}
for l in open(root + "/db/const.txt", encoding="latin-1"):
    m = re.match(r"^(b\w+)\s+(\d+)", l)
    if m: const[m.group(1).lower()] = int(m.group(2))
# SP_ enum values from map.h
mh = open(root + "/src/map/map.h", encoding="latin-1").read()
enum = {}
i = mh.index("enum _sp")
body = mh[i:mh.index("};", i)]
body = re.sub(r"//[^\n]*|/\*.*?\*/", "", body, flags=re.S)
cur = -1
for tok in body[body.index("{") + 1:].split(","):
    tok = tok.strip()
    if not tok: continue
    m = re.match(r"(SP_\w+)\s*(?:=\s*(\w+))?", tok)
    if not m: continue
    cur = int(m.group(2), 0) if m.group(2) and m.group(2)[0].isdigit() else (enum[m.group(2)] if m.group(2) else cur + 1)
    enum[m.group(1)] = cur
starts = [(n, src.index("int pc_bonus%s(" % ("" if n == 1 else n))) for n in (1, 2, 3, 4, 5)]
starts.append((6, src.index("\n", starts[-1][1] + 4000)))
handled = {}
for k in range(5):
    n, a = starts[k]; b = starts[k + 1][1]
    handled[n] = set(enum[x] for x in re.findall(r"case\s+(SP_\w+)\s*:", src[a:b]) if x in enum)
used = collections.defaultdict(list)
for f in ("item_db.txt", "item_db2.txt"):
    for l in open(root + "/db/" + f, encoding="latin-1"):
        if not l[:1].isdigit(): continue
        l = l.split("},{", 1)[0]  # the use script only (equip/unequip scripts are not bonuses)
        l = re.sub(r"/\*.*?\*/", "", l)
        iid = l.split(",", 1)[0]
        for m in re.finditer(r"\bbonus([2-5]?)\s+(b\w+)", l):
            used[(int(m.group(1) or 1), m.group(2))].append(iid)
bad = []
for (n, name), ids in sorted(used.items()):
    if name.lower() not in const:
        bad.append(("NO CONST", n, name, len(ids), ids[:6])); continue
    if const[name.lower()] not in handled[n]:
        bad.append(("UNHANDLED", n, name, len(ids), ids[:6]))
for b in bad: print(*b)
print("bonus kinds used:", len(used), "problems:", len(bad))
