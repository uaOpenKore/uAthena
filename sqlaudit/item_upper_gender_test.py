#!/usr/bin/env python3
"""Items a player uses or equips must have Upper and Gender set in item_db*.txt.

An empty column is read as 0 by itemdb.c: Upper 0 = no class may use it,
Gender 0 = female only. pc_isUseitem then refuses the item and the client
gets "used 0" (Syrups 11621-11624, report 13.12).
Weapons and ammo also need an equip location: with an empty Loc itemdb.c turns them into etc items
("equipment with no equip-field", Silver Bullet / cannon balls, prod log 13.12).
Usage: item_upper_gender_test.py <server root>
"""
import glob, os, sys

USED = {'0', '2', '4', '5', '10', '11', '18'}  # heal, usable, weapon, armor, ammo, delay-consume, cash


def bad_items(root):
    out = []
    for f in sorted(glob.glob(os.path.join(root, 'db', 'item_db*.txt'))):
        for n, line in enumerate(open(f, encoding='latin-1'), 1):
            if line.startswith('//') or not line.strip():
                continue
            p = line.split(',')
            if len(p) < 20 or p[3].strip() not in USED:
                continue
            if p[12].strip() == '' or p[13].strip() == '':
                out.append('%s:%d %s %s empty Upper/Gender' % (os.path.basename(f), n, p[0], p[1]))
            if p[3].strip() in ('4', '10') and p[14].strip() in ('', '0'):
                out.append('%s:%d %s %s no equip location' % (os.path.basename(f), n, p[0], p[1]))
    return out


if __name__ == '__main__':
    bad = bad_items(sys.argv[1] if len(sys.argv) > 1 else '.')
    for b in bad:
        print('bad item:', b)
    print('FAIL %d items' % len(bad) if bad else 'OK')
    sys.exit(1 if bad else 0)
