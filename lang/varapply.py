#!/usr/bin/env python3
"""Append 5-language rows to the NPC dictionaries. Input: a python file defining T = [(en, ua, ru, it, ja, zh_TW), ...].
Skips a language whose dictionary already has the key; refuses rows whose ^RRGGBB codes differ from the English."""
import os, re, sys
D = os.path.dirname(os.path.abspath(__file__)); DB = os.path.join(os.path.dirname(D), "tick64", "db")
L = [("ua", "cp1251"), ("ru", "cp1251"), ("it", "utf-8"), ("ja", "utf-8"), ("zh_TW", "utf-8")]
def esc(s): return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n")
ns = {}; exec(open(sys.argv[1], encoding="utf-8").read(), ns); T = ns["T"]
col = lambda s: re.findall(r"\^[0-9A-Fa-f]{6}", s)
bad = [r[0] for r in T if any(col(x) != col(r[0]) for x in r[1:])]
if bad: print("colour mismatch:", bad); sys.exit(1)
for k, (code, enc) in enumerate(L):
    p = os.path.join(DB, "lang_%s.txt" % code)
    have = set(l.split("\t", 1)[0] for l in open(p, encoding=enc, errors="replace") if "\t" in l)
    n = 0
    with open(p, "a", encoding=enc) as f:
        for r in T:
            if esc(r[0]) in have or not r[k + 1]: continue
            r[k + 1].encode(enc)  # raises before writing a half line if the text does not fit the codepage
            f.write("%s\t%s\n" % (esc(r[0]), esc(r[k + 1]))); n += 1
    print(code, n)
