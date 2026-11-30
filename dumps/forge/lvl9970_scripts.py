#!/usr/bin/env python3
"""[lvl9970] Renewal backport scripts: a requirement of base level 100+ becomes base 99 + job 70 (S. 2026-11-30:
max level is 99). Run after regenerating npc/backport/re_* (idempotent: a rewritten check has no 100+ left).
 - min check   BaseLevel < N / BaseLevel >= N / BaseLevel > N-1 (N >= 100) -> (BaseLevel < 99 || JobLevel < 70)
                                                                            / (BaseLevel >= 99 && JobLevel >= 70)
 - level bands (Eden boards): the upper end of a band right after its min check, and a 'too high' check, open up
   (BaseLevel < 256 / BaseLevel > 255), so a 99/70 player reaches every band
 - lines that already weigh JobLevel (3rd-class exp formulas) or carry a pre-Renewal bound (< 99) stay as they are
 - the level in the NPC's words right after a rewritten check reads '99 (job 70)'
Usage: python3 dumps/forge/lvl9970_scripts.py <uAthena tree>"""
import sys, os, re, glob
root = sys.argv[1] if len(sys.argv) > 1 else "."
ATOM = re.compile(r"BaseLevel\s*(<=|>=|<|>)\s*(\d+)")
MIN_LT, MIN_GE = "(BaseLevel < 99 || JobLevel < 70)", "(BaseLevel >= 99 && JobLevel >= 70)"
WORD = re.compile(r"(?i)((?:base )?(?:level|lv\.?)\s*(?:\^[0-9A-Fa-f]{6})?)(1\d\d|2[0-5]\d)(?!\d)")
total = 0
for p in sorted(glob.glob(os.path.join(root, "npc/backport/re_*/*.txt"))):
    lines = open(p, encoding="latin-1").read().split("\n")
    changed = 0
    last_min = -100  # line of the last rewritten '<' min check (a band ladder follows it)
    for i, ln in enumerate(lines):
        code = ln.split("//")[0] if not ln.lstrip().startswith("//") else ""
        if not code or "BaseLevel" not in code or "JobLevel" in code:
            continue
        atoms = [(m.group(1), int(m.group(2)), m) for m in ATOM.finditer(code)]
        if not atoms or any((op in ("<", ">=") and n < 100) or (op in (">", "<=") and n < 99) for op, n, m in atoms):
            continue  # nothing 100+, or a pre-Renewal range that tops out at 99
        if not any((op in ("<", ">=") and n >= 100) or (op in (">", "<=") and n >= 99) for op, n, m in atoms):
            continue
        band = code.lstrip().startswith(("else if", "} else if")) and i - last_min <= 25
        out, pos, first = [], 0, True
        for op, n, m in atoms:
            out.append(code[pos:m.start()])
            if op == "<" and band:                    rep = "BaseLevel < 256"     # a band's upper end
            elif op == "<" and not first:             rep = "BaseLevel < 256"
            elif op == "<":                           rep = MIN_LT
            elif op in (">=",) and first:             rep = MIN_GE
            elif op == ">" and n >= 100 and (not first or band): rep = "BaseLevel > 255"  # too high
            elif op == ">":                           rep = MIN_GE              # > 99: at least 100
            elif op == "<=":                          rep = "BaseLevel <= 255"
            else:                                     rep = MIN_GE
            out.append(rep); pos = m.end(); first = False
        out.append(code[pos:])
        new = "".join(out) + ln[len(code):]
        if new != ln:
            lines[i] = new; changed += 1
            if not band and atoms[0][0] == "<": last_min = i
            for j in range(i + 1, min(len(lines), i + 8)):  # the NPC's words about it
                if "mes " in lines[j] and WORD.search(lines[j]):
                    lines[j] = WORD.sub(lambda mm: mm.group(1) + "99 (job 70)", lines[j])
    if changed:
        open(p, "w", encoding="latin-1", newline="").write("\n".join(lines))
        print(f"{changed:3} {os.path.relpath(p, root)}"); total += changed
print("total", total)
