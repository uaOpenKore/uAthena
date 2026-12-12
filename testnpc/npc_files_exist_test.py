#!/usr/bin/env python3
"""Every npc: line the map-server loads must name a file that exists (S. 2026-12-12: "отключай файлы, которых нету";
prod printed "File not found" for npc/sample/PCLoginEvent.txt and npc/mobs_uaro/airplane.txt at every start).
Follows the import: chain from conf/map_athena.conf, as the map-server does.
Usage: python3 -I npc_files_exist_test.py <server tree (main or txt worktree)>"""
import os, re, sys

os.chdir(sys.argv[1])
seen, miss = set(), []

def walk(conf):
    if conf in seen or not os.path.exists(conf):
        return
    seen.add(conf)
    for n, line in enumerate(open(conf, encoding="latin-1"), 1):
        m = re.match(r"\s*(npc|import)\s*:\s*([^\s/]\S*)", line)
        if not m:
            continue
        if m.group(1) == "import":
            walk(m.group(2))
        elif not os.path.exists(m.group(2)):
            miss.append("%s:%d %s" % (conf, n, m.group(2)))

walk("conf/map_athena.conf")
print("%d conf files read" % len(seen))
for m in miss:
    print("FAIL missing npc file: " + m)
print("ALL PASSED" if not miss else "%d FAILED" % len(miss))
sys.exit(1 if miss else 0)
