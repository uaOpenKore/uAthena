#!/usr/bin/env python3
# Fill missing drops / cards of mobs that actually appear in the game, from rAthena and Hercules.
#   fill-mob-drops.py <uAthena root> <ref dir> [--write]
# <ref dir> layout: db/pre-re/mob_db.yml, db/re/mob_db.yml, db/re/item_db_etc.yml (rAthena),
#                   herc_pre.conf, herc_re.conf (Hercules db/{pre-re,re}/mob_db.conf).
# Scope: a mob counts if it is spawned by a map spawn line, by a script monster()/areamonster() call,
# or can come out of a Dead/Bloody Branch, Poring Box or similar list (db/mob_{branch,poring,boss,pouch}.txt).
#  1. Empty drop table (all 8 normal drops 0): drops copied from the first reference that knows the
#     mob: rAthena pre-re, then rAthena re, then Hercules pre-re, then Hercules re.
#  2. No card in the card slot: the card from the first reference that has one (pre-re, re, Hercules).
#     A non-card item sitting in the card slot moves to a free drop slot. Card items we lack are added to
#     item_db2.txt from rAthena re item_db_etc.yml with the same script sanitizer as
#     backport-renewal-cards.py (unknown tokens -> {} so the card is still collectible).
# Items we do not have are skipped and listed. Nothing is written without --write.
import glob, os, re, sys

UA, REF = sys.argv[1], sys.argv[2]
WRITE = '--write' in sys.argv
DB = os.path.join(UA, 'db')

# ---- our item db ----------------------------------------------------------------
items, item_ids, item_type = {}, set(), {}
for fn in ('item_db.txt', 'item_db2.txt'):
    for ln in open(os.path.join(DB, fn), encoding='latin-1'):
        p = ln.split(',')
        if ln.startswith('//') or len(p) < 4 or not p[0].isdigit(): continue
        iid = int(p[0]); item_ids.add(iid); item_type[iid] = p[3].strip()
        items.setdefault(p[1].strip().upper(), iid)

# ---- references -------------------------------------------------------------------
def ra_mobs(path):
    d, cur, sec = {}, None, None
    for ln in open(path, encoding='utf-8'):
        m = re.match(r'  - Id: (\d+)\s*$', ln)
        if m: cur = int(m.group(1)); d[cur] = []; sec = None; continue
        if cur is None: continue
        if ln.startswith('    Drops:'): sec = 1
        elif re.match(r'    \w', ln): sec = None
        elif sec and '- Item:' in ln: d[cur].append([ln.split(':', 1)[1].strip().upper(), 0])
        elif sec and re.match(r'\s+Rate:', ln): d[cur][-1][1] = int(ln.split(':')[1])
    return d

def he_mobs(path):
    d, cur, sec = {}, None, None
    for ln in open(path, encoding='utf-8'):
        m = re.match(r'\tId: (\d+)\s*$', ln)
        if m: cur = int(m.group(1)); d[cur] = []; sec = None; continue
        if cur is None: continue
        if re.match(r'\tDrops: \{', ln): sec = 1; continue
        if re.match(r'\t\}', ln): sec = None
        m = re.match(r'\t\t(\w+): (\d+)', ln)
        if sec and m: d[cur].append([m.group(1).upper(), int(m.group(2))])
    return d

REFS = [('rAthena pre-re', ra_mobs(os.path.join(REF, 'db/pre-re/mob_db.yml'))),
        ('rAthena re', ra_mobs(os.path.join(REF, 'db/re/mob_db.yml'))),
        ('Hercules pre-re', he_mobs(os.path.join(REF, 'herc_pre.conf'))),
        ('Hercules re', he_mobs(os.path.join(REF, 'herc_re.conf')))]

# ---- card defs + script sanitizer (same rules as backport-renewal-cards.py) -------
consts = {l.split()[0].upper() for l in open(os.path.join(DB, 'const.txt'), encoding='latin-1')
          if l.strip() and not l.startswith('//')}
src = open(os.path.join(UA, 'src/map/script.c'), encoding='latin-1').read()
buildins = {m.upper() for m in re.findall(r'BUILDIN_DEF\(\s*(\w+)', src)}
buildins |= {m.upper() for m in re.findall(r'BUILDIN_DEF2\(\s*\w+\s*,\s*"([^"]+)"', src)}
skills = set()
for ln in open(os.path.join(DB, 'skill_db.txt'), encoding='latin-1'):
    p = ln.strip().split(',')
    if len(p) > 16 and p[0].isdigit(): skills.add(p[15].strip().upper())
RESERVED = {w.upper() for w in (
    'if else for while do switch case default break continue end return callsub callfunc goto set '
    'getrefine readparam isequipped getskilllv BaseLevel JobLevel BaseClass Class Upper Sex Zeny '
    'Hp MaxHp Sp MaxSp BaseJob Job Str Agi Vit Int Dex Luk Hit Flee Flee2 Def Mdef Atk Matk Aspd Crit '
    'Weight MaxWeight').split()}
KNOWN = consts | buildins | skills | RESERVED

def script_is_safe(sc):
    if not sc: return True
    if '.@' in sc or re.search(r'\bbonus\s+[A-Za-z_]\w*\s*;', sc): return False
    for q in re.findall(r'"([^"]*)"', sc):
        if q and q.upper() not in skills: return False
    s = re.sub(r'"[^"]*"', ' ', sc)
    s = re.sub(r"[\$\.'#@]+[A-Za-z_]\w*", ' ', s)
    return all(t.upper() in KNOWN for t in re.findall(r'[A-Za-z_]\w*', s))

LOC = {'Head_Low': 1, 'Right_Hand': 2, 'Garment': 4, 'Left_Accessory': 8, 'Armor': 16, 'Left_Hand': 32,
       'Shoes': 64, 'Right_Accessory': 128, 'Head_Top': 256, 'Head_Mid': 512, 'Both_Hand': 34, 'Both_Accessory': 136}

def ra_cards(path):
    out, cur, sub, insc, scr = {}, None, None, False, []
    def close():
        if cur is not None: cur['Script'] = ' '.join(x for x in scr if x)
    for raw in open(path, encoding='utf-8'):
        ln = raw.rstrip('\n')
        m = re.match(r'^  - Id:\s*(\d+)', ln)
        if m:
            close(); cur = {'Id': int(m.group(1)), 'Locs': []}; out[cur['Id']] = cur; sub = None; insc = False; scr = []
            continue
        if cur is None: continue
        if insc:
            if re.match(r'^    \w+:', ln): insc = False
            else: scr.append(ln.strip()); continue
        f = re.match(r'^    (\w+):\s*(.*)$', ln)
        if f:
            k, v = f.group(1), f.group(2).strip()
            if k == 'Script' and v == '|': insc = True; scr = []
            elif k == 'Locations': sub = 'loc'
            else: cur[k] = v; sub = None
            continue
        n = re.match(r'^      (\w+):\s*(true)?', ln)
        if n and sub == 'loc': cur['Locs'].append(n.group(1))
    close()
    return {v['AegisName'].upper(): v for v in out.values() if v.get('Type') == 'Card' and 'AegisName' in v}

CARDS = ra_cards(os.path.join(REF, 'db/re/item_db_etc.yml'))

# Hand ports of renewal card scripts the sanitizer rejects ('.@' vars, renewal-only races/consts).
# Same effect in uAthena terms: getiteminfo(id,11) = weapon type (3 two-handed sword, 11 bow);
# bAspd = +1 flat ASPD per point in both engines; RC_Player_Human/Doram do not exist (players are DemiHuman).
MANUAL = {
    'HARDROCK_MOMMOS_CARD': 'bonus bDef,5; if (getrefine()>=12) { bonus bDef,20; bonus bMaxHPrate,10; } if (getrefine()>=14) bonus bMaxHPrate,3;',
    'TENDRILION_CARD': 'bonus bCritical,5; if (getrefine()>=12) bonus bBaseAtk,35; if (getrefine()>=14) bonus bCritical,10;',
    'PANAT_CARD': 'bonus bBaseAtk,10; if (getiteminfo(getequipid(EQI_HAND_R),11)==3) { if (getrefine()>=10) bonus bAspd,1; if (getrefine()>=14) bonus bAspd,1; }',
    'BEHOLDER_MASTER_CARD': 'bonus bLongAtkRate,3; if (getiteminfo(getequipid(EQI_HAND_R),11)==11) { if (getrefine()>=10) bonus bAspd,1; if (getrefine()>=14) bonus bAspd,1; }',
    'HEAVY_METALING_CARD': 'bonus bStr,2; if (BaseClass==Job_Merchant) { bonus2 bSkillAtk,"MC_CARTREVOLUTION",50; bonus2 bSkillUseSP,"MC_CARTREVOLUTION",12; }',
    'TIYANAK_CARD': 'bonus2 bCriticalAddRace,RC_DemiHuman,12; bonus2 bCriticalAddRace,RC_Brute,12; bonus2 bCriticalAddRace,RC_Fish,12;',
    'CURUPIRA_CARD': 'bonus2 bMagicAddEle,Ele_Water,3+(getrefine()>=7?5:0)+(getrefine()>=9?7:0);',
    'JAGUAR_CARD': 'bonus2 bMagicAddRace,RC_Brute,10+(getrefine()>=9?5:0);',
    'BOITATA_CARD': 'bonus2 bAddEle,Ele_Wind,40; bonus2 bAddEle,Ele_Earth,40; bonus2 bAddRace,RC_Brute,40; bonus2 bAddRace,RC_Insect,40;',
    # cards already in item_db2 with an empty script (backport-renewal-cards.py) that now drop in game
    'WOOD_GOBLIN_CARD': 'bonus2 bAddEle,Ele_Water,(getrefine()>=9?10:5); bonus2 bAddEle,Ele_Earth,(getrefine()>=9?10:5); bonus2 bSubEle,Ele_Water,-5; bonus2 bSubEle,Ele_Earth,-5;',
    'PIRANHA_CARD': 'bonus2 bAddRace,RC_Fish,(getrefine()>=9?15:10); bonus2 bMagicAddRace,RC_Fish,(getrefine()>=9?15:10);',
    'TOUCAN_CARD': 'bonus2 bMagicAddRace,RC_Insect,(getrefine()>=9?15:10);',
    'JAKUDAM_CARD': 'bonus2 bMagicAddRace,RC_DemiHuman,10;',
    'BRADIUM_GORAM_CARD': 'bonus2 bMagicAddRace,RC_Brute,10;',
    'ANGERNINETAIL_CARD': 'bonus bCritAtkRate,10; bonus bCritical,(getrefine()>=10?15:5);',
    'LIVINGDEAD_CARD': 'bonus bBaseAtk,20; bonus bUnbreakableWeapon,0; bonus bUnbreakableArmor,0;',
    'ENGKANTO_CARD': 'bonus2 bAddEle,Ele_Poison,30; bonus2 bMagicAddEle,Ele_Poison,30; bonus2 bIgnoreDefRate,RC_Plant,30;',
    # need bMatk / bMagicAtkEle (src: SP_MATK, SP_MAGIC_ATK_ELE, 2047-2048)
    'SCARABA_CARD': 'bonus bMatk,20; bonus bMaxSPrate,-1;',
    'TIKBALANG_CARD': 'bonus bMatk,10; bonus2 bMagicAtkEle,Ele_Wind,(getrefine()>=9?10:5);',
    'ANTIQUEBOOK_CARD': 'bonus bMatk,5*(readparam(bInt)/10);',
    'LICHTERNB_CARD': 'bonus bMatk,10; bonus2 bMagicAtkEle,Ele_Water,(getrefine()>=9?10:5);',
    'LICHTERNY_CARD': 'bonus bMatk,10; bonus2 bMagicAtkEle,Ele_Ghost,(getrefine()>=9?10:5);',
    'LICHTERNR_CARD': 'bonus bMatk,10; bonus2 bMagicAtkEle,Ele_Fire,(getrefine()>=9?10:5);',
    'LICHTERNG_CARD': 'bonus bMatk,10; bonus2 bMagicAtkEle,Ele_Earth,(getrefine()>=9?10:5);',
    'MAVKA_CARD': 'bonus2 bMagicAtkEle,Ele_Fire,20; bonus2 bMagicAtkEle,Ele_Earth,20;',
    'HEADLESS_MULE_CARD': 'bonus2 bMagicAtkEle,Ele_Water,20; bonus2 bMagicAtkEle,Ele_Holy,20;',
    'BITTERBONGUN_CARD': 'bonus bBaseAtk,20; bonus bMatk,20;',
    'BITTERMUNAK_CARD': 'bonus bBaseAtk,15; bonus bMatk,15;',
    'BITTERSOHEE_CARD': 'bonus bMatk,10; if (getrefine()>=10) bonus bMatkRate,2;',
    'SWEETNIGHTM_CARD': 'bonus bMatk,20; bonus bNoCastCancel,0;',
    'FAITHFULMANAGER_CARD': 'bonus bBaseAtk,5; bonus bMatk,5; if (getiteminfo(getequipid(EQI_HAND_R),11)==15) { if (getrefine()>=10) { bonus bBaseAtk,20; bonus bMatk,20; } if (getrefine()>=14) { bonus bBaseAtk,20; bonus bMatk,20; } }',
    # S. 2026-12-06 (cards_not_working.xlsx): replacements for renewal mechanics we do not have
    'Q_SCARABA_CARD': 'bonus2 bAddRace2,RC2_SCARABA,30; bonus3 bAddRace2DropItem,603,RC2_SCARABA,50;',
    'MIMING_CARD': 'bonus2 bAddEff,Eff_Stun,300;',
    'LITTLE_FATUM_CARD': 'bonus2 bAddEffMagic,Eff_Silence,1000;',
    'RED_ERUMA_CARD': 'bonus2 bAddEffMagic,Eff_Curse,100;',
    'MATTDRAINLIAR_CARD': 'bonus2 bSubEle,Ele_Fire,25;',
    'LEAK_CARD': 'bonus bStr,3; bonus2 bAddEffWhenHit,Eff_Confusion,100; bonus2 bAddEffWhenHit,Eff_Stun,100; bonus2 bAddEffMagicWhenHit,Eff_Confusion,100; bonus2 bAddEffMagicWhenHit,Eff_Stun,100;',
    'BANASPATY_CARD': 'bonus2 bBreakEleImmune,Ele_Fire,100;',
    'BITTERARCHERSK_CARD': 'if (getiteminfo(getequipid(EQI_HAND_R),11)==11) { bonus3 bAutoSpell,"AC_DOUBLE",5,30; if (getrefine()>=15) bonus bLongAtkRate,20; }',
}

# ---- what is in the game ----------------------------------------------------------
live = set()
for f in glob.glob(os.path.join(UA, 'npc/**/*.txt'), recursive=True):
    for ln in open(f, encoding='latin-1', errors='ignore'):
        if ln.lstrip().startswith('//'): continue
        m = re.search(r'\t(?:boss_)?monster\t[^\t]*\t(\d+)', ln)
        if m: live.add(int(m.group(1)))
        for m in re.finditer(r'\b(?:area)?monster\s*\(?\s*"[^"]*"\s*,[^;]*?,\s*"[^"]*"\s*,\s*(\d{4,5})', ln):
            live.add(int(m.group(1)))
for fn in ('mob_branch.txt', 'mob_poring.txt', 'mob_boss.txt', 'mob_pouch.txt'):
    p = os.path.join(DB, fn)
    if os.path.exists(p):
        for ln in open(p, encoding='latin-1'):
            x = ln.split(',')
            if not ln.startswith('//') and x[0].strip().isdigit(): live.add(int(x[0]))

# ---- plan -------------------------------------------------------------------------
new_cards, log, missing = {}, [], set()

def resolve(aegis):
    if aegis in items: return items[aegis]
    if aegis in new_cards: return new_cards[aegis][0]
    c = CARDS.get(aegis)
    if c and c['Id'] not in item_ids:
        sc = c.get('Script', '')
        if aegis in MANUAL:
            assert script_is_safe(MANUAL[aegis]), aegis
            body = '{ %s }' % MANUAL[aegis]
        else: body = '{ %s }' % sc if sc and script_is_safe(sc) else '{}'
        loc = sum(LOC.get(l, 0) for l in c['Locs'])
        name = (c.get('Name') or c['AegisName']).replace(',', ' ')
        new_cards[aegis] = (c['Id'], '%d,%s,%s,6,%s,,%s,,,,,,,,%d,,,,,%s,{},{}' % (
            c['Id'], c['AegisName'], name, c.get('Buy', '20'), c.get('Weight', '10'), loc, body),
            body != '{}', sc)
        return c['Id']
    missing.add(aegis)
    return None

def is_card(iid): return item_type.get(iid) == '6' or any(v[0] == iid for v in new_cards.values())

changed = {}
for fn in ('mob_db.txt', 'mob_db2.txt'):
    path = os.path.join(DB, fn)
    lines = open(path, encoding='latin-1').read().split('\n')
    for n, ln in enumerate(lines):
        x = ln.split(',')
        if len(x) < 58 or not x[0].isdigit(): continue
        mid = int(x[0])
        if mid not in live: continue
        old = list(x)
        drops = [(int(x[38 + 2 * k]), int(x[39 + 2 * k])) for k in range(8)]
        card = (int(x[56]), int(x[57]))
        what = []
        if not any(i for i, _ in drops):
            for src_name, ref in REFS:
                if mid in ref and ref[mid]:
                    got = []
                    for a, r in ref[mid]:
                        if a.endswith('_CARD'): continue
                        iid = resolve(a)
                        if iid and len(got) < 8: got.append((iid, r))
                    drops = got + [(0, 0)] * (8 - len(got))
                    what.append('drops<-' + src_name)
                    break
                if mid in ref and src_name == 'rAthena pre-re':
                    break  # pre-re knows the mob and gives it nothing: keep it that way
        if not (card[0] and is_card(card[0])):
            for src_name, ref in REFS:
                c = [(a, r) for a, r in ref.get(mid, []) if a.endswith('_CARD')]
                if c:
                    iid = resolve(c[0][0])
                    if iid:
                        if card[0]:  # a non-card item in the card slot: keep it as a drop
                            free = [k for k, (i, _) in enumerate(drops) if not i]
                            if free: drops[free[0]] = card
                            else: log.append('%d %s: %d in card slot dropped (no free slot)' % (mid, x[1], card[0]))
                        card = (iid, c[0][1])
                        what.append('card<-' + src_name)
                    break
        if not what: continue
        for k in range(8): x[38 + 2 * k], x[39 + 2 * k] = str(drops[k][0]), str(drops[k][1])
        x[56], x[57] = str(card[0]), str(card[1])
        if x != old:
            lines[n] = ','.join(x)
            changed.setdefault(fn, []).append((mid, x[1], what, drops, card))
    if WRITE and fn in changed:
        open(path, 'w', encoding='latin-1').write('\n'.join(lines))

for fn, rows in changed.items():
    for mid, name, what, drops, card in rows:
        print('%s %d %s %s drops=%s card=%s' % (fn, mid, name, ','.join(what),
              ' '.join('%d:%d' % d for d in drops if d[0]), '%d:%d' % card))
for a, (iid, row, kept, sc) in sorted(new_cards.items(), key=lambda v: v[1][0]):
    print('new card %d %s script=%s%s' % (iid, a, 'kept' if kept else 'EMPTY', '' if kept else '  orig: ' + sc))
for l in log: print('note:', l)
print('missing items (skipped):', sorted(missing))
# hand ports for existing cards whose script is still {}
for fn in ('item_db.txt', 'item_db2.txt'):
    path = os.path.join(DB, fn)
    lines = open(path, encoding='latin-1').read().split('\n')
    hit = 0
    for n, ln in enumerate(lines):
        p = ln.split(',')
        if len(p) > 3 and p[0].isdigit() and p[1].upper() in MANUAL:
            m = re.match(r'^(.*,)(\{.*?\}),\{\},\{\}\s*$', ln)
            want = '{ %s }' % MANUAL[p[1].upper()]
            if m and m.group(2) != want:
                assert script_is_safe(MANUAL[p[1].upper()]), p[1]
                lines[n] = m.group(1) + want + ',{},{}'
                print('ported script', p[0], p[1]); hit += 1
    if WRITE and hit: open(path, 'w', encoding='latin-1').write('\n'.join(lines))
if WRITE and new_cards:
    with open(os.path.join(DB, 'item_db2.txt'), 'a', encoding='latin-1') as o:
        o.write('\n// Cards for in-game mobs that had none (dumps/forge/fill-mob-drops.py)\n')
        for a, (iid, row, kept, sc) in sorted(new_cards.items(), key=lambda v: v[1][0]):
            o.write(row + '\n')
