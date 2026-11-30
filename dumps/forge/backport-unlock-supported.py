"""backport-unlock-supported.py (run from the uAthena root, RA_ROOT set): switch on, in place, the NPC blocks of npc/backport
(re_quests excepted - its generator is current) that the generators commented out for buildins this engine has
now, or for the multiline false positives; their lines go through the quests generator's adapt_text (the
current syntax rules). ORPHAN duplicates of a name that is active again come back too."""
import importlib.util, os, re, sys, glob
spec = importlib.util.spec_from_file_location("gq", "dumps/forge/backport-renewal-quests.py")
gq = importlib.util.module_from_spec(spec); spec.loader.exec_module(gq)
OK_LABELS = {"multiline-call", "multiline-args", "consumeitem"}  # consumeitem: adapt_text makes it delitem
GAP = gq.GAP_BUILTINS
def supported(tok):
    t = tok.strip()
    return t in OK_LABELS or (t.upper() not in GAP and not t.startswith("ET_") and re.match(r"^[a-z_0-9]+$", t) is not None)
TAG = re.compile(r"^//\[BACKPORT-(?:UNRESOLVED|BOUNDARY):([^\]]*)\] ?")
INDEX = set(l.split()[0] for l in open("db/map_index.txt", encoding="latin-1") if l.strip() and not l.startswith("//"))
ACTIVE_MAPS = set(l.split()[1] for l in open("conf/maps_athena.conf") if l.startswith("map: "))
GAPTAG = re.compile(r"^(\s*)//\[BACKPORT-GAP:([^\]]*)\] ?")
files = [f for f in glob.glob("npc/backport/**/*.txt", recursive=True) if "/re_quests/" not in f]
stats = {}
for f in files:
    raw = open(f, encoding="latin-1").read()
    L = raw.split("\n")
    out, i, n_on = [], 0, 0
    while i < len(L):
        m = TAG.match(L[i])
        if not m:
            out.append(L[i]); i += 1; continue
        toks = m.group(1)
        kind = "BOUNDARY" if L[i].startswith("//[BACKPORT-BOUNDARY:") else "UNRESOLVED"
        j = i
        while j < len(L) and L[j].startswith("//[BACKPORT-%s:%s]" % (kind, toks)): j += 1
        blk = L[i:j]
        ok_ = False if kind == "BOUNDARY" else all(supported(t) for t in toks.split(","))  # BOUNDARY: regenerate instead
        if ok_:
            body = []
            for b in blk:
                b = TAG.sub("", b, count=1)
                g = GAPTAG.match(b)
                if g and all(supported(t) for t in g.group(2).split(",")):
                    b = g.group(1) + b[g.end():]
                body.append(b)
            text, _ = gq.adapt_text("\n".join(body))
            out += text.split("\n"); n_on += 1
        else:
            out += blk
        i = j
    # a line the generator commented for a buildin this engine has now comes back (adapted) - also in active blocks
    def in_commented_block(k):   # the nearest real lines around it are block-commented (BOUNDARY/DEDUP/...)
        def near(rng):
            for q in rng:
                t = out[q].strip()
                if t and not GAPTAG.match(out[q]):
                    return out[q].startswith("//[BACKPORT-") and not out[q].startswith("//[BACKPORT-GAP")
            return False
        return near(range(k - 1, -1, -1)) or near(range(k + 1, len(out)))
    for k, ln in enumerate(out):
        g = GAPTAG.match(ln)
        if g and all(supported(t) for t in g.group(2).split(",")) and not in_commented_block(k):
            out[k] = gq.adapt_text(g.group(1) + ln[g.end():])[0]
    new = "\n".join(out)
    if new != raw:
        open(f, "w", encoding="latin-1").write(new)
        stats[f] = n_on
# orphans: a duplicate whose source NPC is active again
active = set()
rx = re.compile(r"^[a-z0-9_]+(?:\.gat)?,\d+,\d+,\d+\t+script\t+([^\t]+)\t|^-\t+script\t+([^\t]+)\t")
for f in glob.glob("npc/**/*.txt", recursive=True):
    for l in open(f, encoding="latin-1"):
        m = rx.match(l)
        if m:
            nm = (m.group(1) or m.group(2)).strip()
            active.add(nm); active.update(x for x in nm.split("::") if x)
orph = 0
for f in files:
    raw = open(f, encoding="latin-1").read()
    new = re.sub(r"(?m)^//\[BACKPORT-ORPHAN:([^\]]+)\] (.*)$", lambda m: (m.group(2) if m.group(1) in active else m.group(0)), raw)
    if new != raw:
        orph += raw.count("//[BACKPORT-ORPHAN:") - new.count("//[BACKPORT-ORPHAN:")
        open(f, "w", encoding="latin-1").write(new)
print("blocks on:", sum(stats.values()), "in", len(stats), "files; orphans back:", orph)
for f, n in sorted(stats.items(), key=lambda x: -x[1])[:25]: print("  %3d %s" % (n, f))
# callshop of a shop this server does not have (rAthena barter shops, db/barters.yml): commented, like
# the generators do (buildin_callshop errors at run time otherwise)
shops = set()
srx = re.compile(r"^(?:[a-z0-9_]+(?:\.gat)?,\d+,\d+,\d+|-)\t+(?:shop|cashshop|itemshop|pointshop)\t+([^\t]+)\t")
for f in glob.glob("npc/**/*.txt", recursive=True):
    for l in open(f, encoding="latin-1"):
        m = srx.match(l)
        if m:
            shops.update(x.strip() for x in m.group(1).split("::") if x.strip())
nshop = 0
for f in files + glob.glob("npc/backport/re_quests/*.txt"):
    raw = open(f, encoding="latin-1").read()
    def fix(m):
        global nshop
        if m.group(3) in shops:
            return m.group(0)
        nshop += 1
        return "%s//[BACKPORT-GAP:barter-shop] %s" % (m.group(1), m.group(2))
    new = re.sub(r'(?m)^(\s*)((?:callshop)\s*\(?\s*"([^"]+)".*)$', fix, raw)
    if new != raw:
        open(f, "w", encoding="latin-1").write(new)
print("callshop of missing shops commented:", nshop)
