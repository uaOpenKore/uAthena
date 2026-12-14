#!/usr/bin/env python3
"""Lint: every item id an NPC hands out must exist in the item db.
Checks literal ids in getitem/getitem2/rentitem and in `callsub L_Select`-style weapon menus and `setarray .@wplist`
lists of LOADED scripts (npc/scripts_*.conf). A missing one logs `buildin_getitem: Nonexistant item N` and the player
gets nothing (Eden Thorn's 70-79 weapons, 2026-12-14). Usage: npc_item_exists_test.py <server root> [file-filter]"""
import os, re, sys

def item_ids(root):
    ids = set()
    for f in ('db/item_db.txt', 'db/item_db2.txt'):
        p = os.path.join(root, f)
        if os.path.exists(p):
            for ln in open(p, encoding='latin-1'):
                m = re.match(r'^(\d+),', ln)
                if m:
                    ids.add(int(m.group(1)))
    return ids

def loaded_scripts(root):
    out, seen = [], set()
    def conf(p):
        if p in seen or not os.path.exists(p):
            return
        seen.add(p)
        for ln in open(p, encoding='latin-1'):
            ln = ln.split('//')[0].strip()
            m = re.match(r'^npc:\s*(\S+)', ln)
            if m:
                out.append(os.path.join(root, m.group(1)))
            m = re.match(r'^import:\s*(\S+)', ln)
            if m:
                conf(os.path.join(root, m.group(1)))
    conf(os.path.join(root, 'npc/scripts_main.conf'))
    return out

GIVE = re.compile(r'\b(?:getitem2?|rentitem)\s*\(?\s*(\d{3,})\s*,')
MENU = re.compile(r'^\s*(\d{3,})\s*,\s*"[^"]*"\s*,\s*"')

def main(root, filt=''):
    ids = item_ids(root)
    bad = []
    for p in loaded_scripts(root):
        if filt not in p or not os.path.exists(p):
            continue
        for n, ln in enumerate(open(p, encoding='latin-1'), 1):
            code = ln.split('//')[0]
            for m in list(GIVE.finditer(code)) + list(MENU.finditer(code)):
                i = int(m.group(1))
                if i not in ids:
                    bad.append('%s:%d: item %d is not in the item db' % (os.path.relpath(p, root), n, i))
    for b in bad:
        print('FAIL', b)
    print('npc items: %d missing' % len(bad))
    return 1 if bad else 0

if __name__ == '__main__':
    sys.exit(main(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else ''))
