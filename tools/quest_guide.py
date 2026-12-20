#!/usr/bin/env python3
"""Usage: python3 tools/quest_guide.py <uAthena root> <out dir>  (S. 2026-12-20)

Quest reward guide for the phpBB forum (BBCode), RU + EN, from the loaded uAthena NPC scripts.

Each getitem of an equipment / card is one reward; what it takes is read from the script text just before it
(from the previous getitem or label / case / menu branch): its delitem lines and Zeny taken."""
import os, re, sys
from collections import defaultdict

ROOT, OUTDIR = sys.argv[1], sys.argv[2]
sys.path.insert(0, os.path.dirname(__file__))

def read(p):
    with open(os.path.join(ROOT, p), 'rb') as f:
        return f.read().decode('cp1251', errors='replace')

# ---- loaded files (scripts_main.conf and its imports, delnpc honoured)
loaded, seen = [], set()
def conf(p):
    if p in seen or not os.path.exists(os.path.join(ROOT, p)):
        return
    seen.add(p)
    for line in read(p).splitlines():
        line = line.split('//')[0].strip()
        m = re.match(r'(npc|import|delnpc)\s*:\s*(\S+)', line)
        if not m:
            continue
        k, v = m.groups()
        if k == 'import':
            conf(v)
        elif k == 'npc' and v not in loaded:
            loaded.append(v)
        elif k == 'delnpc' and v in loaded:
            loaded.remove(v)
conf('npc/scripts_main.conf')

# ---- items
items = {}
for dbf in ('db/item_db.txt', 'db/item_db2.txt'):
    for line in read(dbf).splitlines():
        if not line or not line[0].isdigit():
            continue
        f = line.split(',')
        if len(f) < 19:
            continue
        def num(s):
            s = s.strip()
            try:
                return int(s, 0) if s else 0
            except ValueError:
                return 0
        items[int(f[0])] = dict(id=int(f[0]), aegis=f[1], name=f[2].replace('_', ' '), type=num(f[3]),
                                slots=num(f[10]), loc=num(f[14]), view=num(f[18]))
by_aegis = {v['aegis'].lower(): k for k, v in items.items()}

def item_of(tok):
    tok = tok.strip().strip('"')
    if re.fullmatch(r'\d+', tok):
        i = int(tok)
        return i if i in items else None
    return by_aegis.get(tok.lower())

# ---- RU dictionary for NPC names ("[Name]" lines)
ru = {}
for line in read('db/lang_ru.txt').splitlines():
    if '\t' in line and line.startswith('['):
        en, tr = line.split('\t', 1)
        if en.endswith(']'):
            ru[en[1:-1]] = tr.strip()[1:-1] if tr.strip().startswith('[') else tr.strip()

# ---- categories
WEAPON = {1: ('Кинжалы', 'Daggers'), 2: ('Одноручные мечи', 'One-handed swords'), 3: ('Двуручные мечи', 'Two-handed swords'),
          4: ('Одноручные копья', 'One-handed spears'), 5: ('Двуручные копья', 'Two-handed spears'),
          6: ('Одноручные топоры', 'One-handed axes'), 7: ('Двуручные топоры', 'Two-handed axes'), 8: ('Булавы', 'Maces'),
          10: ('Посохи', 'Staves'), 11: ('Луки', 'Bows'), 12: ('Кастеты', 'Knuckles'),
          13: ('Музыкальные инструменты', 'Instruments'), 14: ('Кнуты', 'Whips'), 15: ('Книги', 'Books'),
          16: ('Катары', 'Katars'), 17: ('Револьверы', 'Revolvers'), 18: ('Винтовки', 'Rifles'),
          19: ('Гатлинги', 'Gatling guns'), 20: ('Дробовики', 'Shotguns'), 21: ('Гранатомёты', 'Grenade launchers'),
          22: ('Хуума-сюрикены', 'Huuma shuriken'), 23: ('Двуручные посохи', 'Two-handed staves')}

def category(it):
    """(group order, group RU, group EN, sub order, sub RU, sub EN) or None to leave out."""
    t, loc = it['type'], it['loc']
    if t == 5 and loc & (256 | 512 | 1):
        if loc & 256:
            sub = (0, 'Верхние', 'Upper')
        elif loc & 512:
            sub = (1, 'Средние', 'Middle')
        else:
            sub = (2, 'Нижние', 'Lower')
        return (0, 'Головные уборы', 'Headgear') + sub
    if t == 4:
        v = it['view'] if it['view'] in WEAPON else 1
        ru_, en_ = WEAPON.get(it['view'], ('Прочее оружие', 'Other weapons'))
        return (1, 'Оружие', 'Weapons', v, ru_, en_)
    if t == 5:
        for bit, o, r, e in ((16, 0, 'Броня', 'Armor'), (32, 1, 'Щиты', 'Shields'), (4, 2, 'Плащи', 'Garments'),
                             (64, 3, 'Обувь', 'Footgear'), (136, 4, 'Аксессуары', 'Accessories')):
            if loc & bit:
                return (2, 'Броня и аксессуары', 'Armor and accessories', o, r, e)
        return None
    if t == 6:
        return (3, 'Карты', 'Cards', 0, '', '')
    return None

# ---- scan
HDR = re.compile(r'^([\w@\-]+),(\d+),(\d+),(\d+)\t(script|duplicate\(([^)]*)\))\t([^\t]+)\t', re.M)
FLOAT = re.compile(r'^-\t(script)\t([^\t]+)\t', re.M)
GET = re.compile(r'\bgetitem2?\s*\(?\s*([\w"]+)\s*,\s*([^,;)]+)')
DEL = re.compile(r'\bdelitem\s*\(?\s*([\w"]+)\s*,\s*([^,;)]+)')
ZENY = re.compile(r'set\s+Zeny\s*,\s*Zeny\s*-\s*(\d+)|Zeny\s*-=\s*(\d+)')
BREAK = re.compile(r'^\s*(?:[A-Za-z_]\w*:\s*$|case\s+\d+\s*:)|\bselect\s*\(|\bmenu\b', re.M)

def amount(a):
    a = a.strip()
    return int(a) if re.fullmatch(r'\d+', a) else None

def visible(name):
    v = name.split('::')[0].split('#')[0].strip()
    return v or name.split('::')[0].lstrip('#').strip()  # a hidden name ("#knife"): its tag

rewards = []      # dict(item, file, npc, where[list], needs[list of (id,amt)], zeny)
dup_where = defaultdict(list)  # hidden name -> locations of its duplicates
floating = {}
for path in loaded:
    if not os.path.exists(os.path.join(ROOT, path)):
        continue
    text = read(path)
    text = re.sub(r'/\*.*?\*/', lambda m: '\n' * m.group(0).count('\n'), text, flags=re.S)
    text = re.sub(r'//[^\n]*', '', text)
    heads = sorted([(m.start(), m) for m in HDR.finditer(text)] + [(m.start(), m) for m in FLOAT.finditer(text)],
                   key=lambda x: x[0])
    for idx, (pos, m) in enumerate(heads):
        end = heads[idx + 1][0] if idx + 1 < len(heads) else len(text)
        body = text[pos:end]
        if m.re is HDR:
            mp, x, y, _, kind, dupof, name = m.groups()
            if dupof:
                dup_where[dupof.strip()].append((mp, int(x), int(y), name.strip()))
                continue
            where = [(mp, int(x), int(y))]
        else:
            name, where = m.group(2), []
        full = name.strip()
        last = 0
        for g in GET.finditer(body):
            it = item_of(g.group(1))
            seg_start = last
            for b in BREAK.finditer(body, last, g.start()):
                seg_start = b.start()
            last = g.end()
            if not it or not category(items[it]):
                continue
            seg = body[seg_start:g.start()]
            needs = [(i, amount(a)) for i, a in ((item_of(d.group(1)), d.group(2)) for d in DEL.finditer(seg)) if i]
            zeny = sum(int(a or b) for a, b in ZENY.findall(seg))
            rewards.append(dict(item=it, file=path, npc=full, where=where, needs=needs, zeny=zeny))

# floating NPCs: their duplicates' places
for r in rewards:
    if not r['where']:
        key = r['npc'].split('::')[-1] if '::' in r['npc'] else r['npc']
        for k in (r['npc'], key, visible(r['npc'])):
            if k in dup_where:
                r['where'] = [(m, x, y) for m, x, y, _ in dup_where[k]]
                break

# dedupe: one line per (item, npc, needs)
uniq = {}
for r in rewards:
    k = (r['item'], visible(r['npc']), tuple(r['needs']), r['zeny'])
    if k in uniq:
        for w in r['where']:
            if w not in uniq[k]['where']:
                uniq[k]['where'].append(w)
    else:
        uniq[k] = r
rewards = list(uniq.values())
# a reward with no requirement seen, while the same NPC's same reward has one elsewhere: the requirement-less one is
# another branch of the same exchange (a re-check, a reprint): dropped
withneeds = {(r['item'], visible(r['npc'])) for r in rewards if r['needs'] or r['zeny']}
rewards = [r for r in rewards if r['needs'] or r['zeny'] or (r['item'], visible(r['npc'])) not in withneeds]

# file -> quest title (the script header's first "//= " line)
titles = {}
for path in {r['file'] for r in rewards}:
    for line in read(path).splitlines()[:6]:
        m = re.match(r'//=\s+(.+)', line)
        if m and 'eAthena' not in m.group(1) and 'By:' not in m.group(1) and not re.search(r'(?i)rathena|port|token|source:', m.group(1)):
            titles[path] = m.group(1).strip()
            break

def iname(i):
    it = items[i]
    return f"{it['name']}" + (f" [{it['slots']}]" if it['slots'] else '')

def render(lang):
    L = lang == 'ru'
    out = []
    T = {
        'title': ('Гайд: квесты с наградами (снаряжение и карты)', 'Guide: quests with rewards (equipment and cards)'),
        'intro': ('Все NPC сервера, которые выдают снаряжение или карту за выполнение задания. Сортировка: головные уборы, '
                  'оружие по типам, броня и аксессуары, карты. В каждой строке: награда, что нужно отдать, NPC и где он стоит '
                  '(карта и координаты). Составлено по скриптам сервера автоматически: если требований не видно, их '
                  'спрашивает сам NPC (проверка в диалоге, цепочка заданий).',
                  'Every NPC on the server that hands out equipment or a card for a task. Sorted: headgear, weapons by type, '
                  'armor and accessories, cards. Each line: the reward, what you give, the NPC and where it stands (map and '
                  'coordinates). Made from the server scripts automatically: where no requirement is shown, the NPC asks for '
                  'it itself (a check in the dialog, a chain of tasks).'),
        'need': ('Нужно', 'Needs'), 'npc': ('NPC', 'NPC'), 'where': ('Где', 'Where'), 'quest': ('Квест', 'Quest'),
        'nothing': ('спросит NPC', 'the NPC tells'), 'zeny': ('зени', 'zeny'), 'any': ('любое кол-во', 'any amount'),
        'nowhere': ('вызывается из других NPC / событий', 'called by other NPCs / events'),
    }
    t = lambda k: T[k][0 if L else 1]
    out.append(f"[size=150][b]{t('title')}[/b][/size]\n")
    out.append(f"[i]{t('intro')}[/i]\n")
    # an NPC with many rewards (a card exchange, a seal quest's headgear pick): one line of its own at the end
    per_npc = defaultdict(list)
    for r in rewards:
        per_npc[(visible(r['npc']), tuple(r['where'][:1]))].append(r)
    bulk = {k for k, v in per_npc.items() if len(v) > 8}
    groups = defaultdict(lambda: defaultdict(list))
    for r in rewards:
        if (visible(r['npc']), tuple(r['where'][:1])) in bulk:
            continue
        c = category(items[r['item']])
        groups[(c[0], c[1], c[2])][(c[3], c[4], c[5])].append(r)
    for g in sorted(groups):
        out.append(f"\n[size=130][b][color=#0060A0]{g[1] if L else g[2]}[/color][/b][/size]")
        for s in sorted(groups[g]):
            if s[1]:
                out.append(f"\n[b][u]{s[1] if L else s[2]}[/u][/b]")
            out.append('[list]')
            for r in sorted(groups[g][s], key=lambda r: items[r['item']]['name']):
                npc_en = visible(r['npc'])
                npc = (ru.get(npc_en) or npc_en) if L else npc_en
                needs = ', '.join(f"{a if a else t('any')} × {iname(i)}" if a != 1 else iname(i) for i, a in r['needs'])
                if r['zeny']:
                    needs = (needs + ', ' if needs else '') + f"{r['zeny']:,} {t('zeny')}".replace(',', ' ')
                where = '; '.join(f"{m} ({x}, {y})" for m, x, y in r['where'][:4]) or t('nowhere')
                quest = titles.get(r['file'], '')
                out.append(f"[*][b]{iname(r['item'])}[/b] — {t('npc')}: [color=#A05000]{npc}[/color], {t('where')}: "
                           f"[b]{where}[/b]" + (f" — [i]{quest}[/i]" if quest else '') +
                           f"\n{t('need')}: {needs or '[i]' + t('nothing') + '[/i]'}")
            out.append('[/list]')
    if bulk:
        out.append(f"\n[size=130][b][color=#0060A0]{'Обмены и NPC с большим выбором наград' if L else 'Exchanges and NPCs with many rewards'}[/color][/b][/size]")
        out.append('[list]')
        for k in sorted(bulk):
            rs = per_npc[k]
            npc_en = k[0]
            npc = (ru.get(npc_en) or npc_en) if L else npc_en
            where = '; '.join(f"{m} ({x}, {y})" for m, x, y in rs[0]['where'][:4]) or t('nowhere')
            quest = titles.get(rs[0]['file'], '')
            cats = defaultdict(int)
            for r in rs:
                c = category(items[r['item']])
                cats[c[1] if L else c[2]] += 1
            what = ', '.join(f"{n} — {c}" for c, n in cats.items())
            names = ', '.join(sorted({iname(r['item']) for r in rs}))
            out.append(f"[*][b]{npc}[/b], {t('where')}: [b]{where}[/b]" + (f" — [i]{quest}[/i]" if quest else '') +
                       f"\n{'Награды' if L else 'Rewards'}: {what}" +
                       (f"\n[size=85]{names}[/size]" if len(rs) <= 120 else ''))
        out.append('[/list]')
    return '\n'.join(out) + '\n'

os.makedirs(OUTDIR, exist_ok=True)
for lang in ('ru', 'en'):
    with open(os.path.join(OUTDIR, f'quest_rewards_{lang}.txt'), 'w', encoding='utf-8') as f:
        f.write(render(lang))
print(len(rewards), 'reward lines')
from collections import Counter
print(Counter(category(items[r['item']])[1] for r in rewards))
