#!/usr/bin/env python3
"""OpenKore NPC-talk portals of this server's Kafras (S. 2026-12-21: «нужно проверить координаты кафр в юОК210, скорее
всего нужно сверстать новую таблицу»).

Usage: python3 tools/gen_kafra_portals.py <uAthena root> [old openkore portals.txt]

Prints one portals.txt line per Kafra teleport destination: `map x y dest dx dy cost c r<teleport> c r<destination>`,
read from the NPC scripts the map-server loads (npc/scripts_main.conf and its imports, `delnpc` honoured): the NPC's own
position, F_Kafra's main menu (which option is "-Use Teleport Service"), the destinations the NPC (or its F_KafSet*
function) puts in @wrpD$ / @wrpP / @wrpC$, and where F_KafTele warps for each name. Menu answers count only the shown
(non-empty) options, as the client sends them. With the old table, it also reports its Kafra lines that no longer match.
"""
import os, re, sys

KAFRA_LINE = re.compile(r'^\S+ \d+ \d+ \S+ \d+ \d+ \d+ c r[23] c r\d+\s*$')  # a Kafra teleport row (main menu
# option 3 or, at a guild Kafra, 4)


def kafra_portals(root):
    """(portals.txt lines, problems) for the Kafras the map-server loads from `root`."""


    def read(p):
        with open(os.path.join(root, p), 'rb') as f:
            return f.read().decode('cp1251', errors='replace')


    loaded, seen = [], set()


    def conf(p):
        if p in seen or not os.path.exists(os.path.join(root, p)):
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


    def strip_comments(t):
        t = re.sub(r'/\*.*?\*/', '', t, flags=re.S)
        return re.sub(r'//[^\n]*', '', t)


    def body_at(t, i):
        """The {...} block starting at t[i] == '{' (strings skipped)."""
        depth, j, n = 0, i, len(t)
        while j < n:
            c = t[j]
            if c == '"':
                j += 1
                while j < n and t[j] != '"':
                    j += 2 if t[j] == '\\' else 1
            elif c == '{':
                depth += 1
            elif c == '}':
                depth -= 1
                if depth == 0:
                    return t[i + 1:j]
            j += 1
        return t[i + 1:]


    texts = {p: strip_comments(read(p)) for p in loaded if os.path.exists(os.path.join(root, p))}

    # functions
    funcs = {}
    for t in texts.values():
        for m in re.finditer(r'^function\t+script\t+(\w+)\t+\{', t, re.M):
            funcs[m.group(1)] = body_at(t, m.end() - 1)

    # F_KafTele: destination name -> (map, x, y)
    tele = {}
    for m in re.finditer(r'if\s*\(\s*@wrpD\$\[@num\]\s*==\s*"([^"]+)"\s*\)\s*warp\s+"([\w@-]+)"\s*,\s*(\d+)\s*,\s*(\d+)',
                         funcs.get('F_KafTele', '')):
        tele[m.group(1)] = (m.group(2).lower(), int(m.group(3)), int(m.group(4)))


    def strings(s):
        return re.findall(r'"([^"]*)"', s)


    def run(body, st, depth=0):
        """The @wrp* statements and the F_Kafra call, in order; callfunc into F_KafSet* functions."""
        for m in re.finditer(r'(cleararray\s+@wrpC\$[^;]*;)|(setarray\s+@wrp([DP])\$?\[0\]\s*,([^;]*);)|'
                             r'(set\s+@wrpC\$\[(\d+)\]\s*,([^;]*);)|(callfunc\s*\(?\s*"(\w+)"\s*([^;]*);)', body):
            if m.group(1):
                st['C'] = {}
            elif m.group(2):
                if m.group(3) == 'D':
                    st['D'] = strings(m.group(4))
                else:
                    st['P'] = [int(x) for x in re.findall(r'-?\d+', m.group(4))]
            elif m.group(5):
                st['C'][int(m.group(6))] = m.group(7).strip()
            elif m.group(8):
                name, args = m.group(9), m.group(10)
                if name == 'F_Kafra':
                    st['kafra'] = [int(x) for x in re.findall(r'-?\d+', args)[:3]]
                    return
                if name in funcs and depth < 4:
                    run(funcs[name], st, depth + 1)


    def main_menu(a0, a1):
        if a0 == 2:
            return ["-Use Storage", "-Use Guild Storage", "-Rent a Cart", "-Use Teleport Service", "-Cancel"]
        if a1 in (1, 2, 3, 5, 6):
            return []  # no teleport option
        if a1 == 4:
            return []  # Einbroch: the option only tells there is none
        return ["-Save", "-Use Storage", "-Use Teleport Service", "-Rent a Cart", "-Guide", "-Other Information Check",
                "-Cancel"]


    NPC = re.compile(r'^([\w@-]+)(?:\.gat)?,(\d+),(\d+),\d+\t+script\t+([^\t]+)\t+[\w-]+,\s*\{', re.M)
    DUP = re.compile(r'^([\w@-]+)(?:\.gat)?,(\d+),(\d+),\d+\t+duplicate\(([^)]*)\)\t+([^\t]+)\t+[\w-]+\s*$', re.M)
    out, kafras, problems = [], [], []
    bodies = {}
    for p, t in texts.items():
        for m in NPC.finditer(t):
            sm, x, y, name = m.group(1).lower(), int(m.group(2)), int(m.group(3)), m.group(4).strip()
            b = body_at(t, m.end() - 1)
            bodies[name.split('::')[-1]] = b
            bodies[name] = b
            if 'F_Kafra' in b:
                kafras.append((sm, x, y, name, b, p))
        for m in DUP.finditer(t):
            src = m.group(4).strip()
            b = bodies.get(src)
            if b and 'F_Kafra' in b:
                kafras.append((m.group(1).lower(), int(m.group(2)), int(m.group(3)), m.group(5).strip(), b, p))

    for sm, x, y, name, b, p in kafras:
        st = {'C': {}, 'D': [], 'P': []}
        run(b, st)
        if 'kafra' not in st:
            continue
        a = st['kafra'] + [0, 0, 0]
        menu = main_menu(a[0], a[1])
        if '-Use Teleport Service' not in menu:
            continue
        r_tele = menu.index('-Use Teleport Service')
        shown = [i for i in sorted(st['C']) if st['C'][i] not in ('""', '')]
        for k, i in enumerate(shown):
            if 'Cancel' in st['C'][i]:
                continue
            if i >= len(st['D']):
                problems.append(f'{sm} {x} {y} {name}: menu line {i} has no destination ({p})')
                continue
            dest = st['D'][i]
            if dest not in tele:
                problems.append(f'{sm} {x} {y} {name}: "{dest}" is not in F_KafTele -- no warp ({p})')
                continue
            dm, dx, dy = tele[dest]
            cost = st['P'][i] if i < len(st['P']) else 0
            out.append(f'{sm} {x} {y} {dm} {dx} {dy} {cost} c r{r_tele} c r{k}')

    return out, problems


if __name__ == '__main__':
    root = sys.argv[1]
    old = sys.argv[2] if len(sys.argv) > 2 else None
    out, problems = kafra_portals(root)
    for line in out:
        print(line)
    for pr in problems:
        print('# ' + pr, file=sys.stderr)

    if old:
        KAF = re.compile(r'^(\S+) (\d+) (\d+) (\S+) (\d+) (\d+) (\d+) c r(\d+) c r(\d+)\s*$')
        ours = {(l.split()[0], l.split()[3]): l for l in out}
        srcs = {(l.split()[0], int(l.split()[1]), int(l.split()[2])) for l in out}
        for l in open(old, encoding='utf-8', errors='replace'):
            m = KAF.match(l.strip())
            if not m:
                continue
            sm, x, y = m.group(1), int(m.group(2)), int(m.group(3))
            near = any(s == sm and abs(sx - x) <= 3 and abs(sy - y) <= 3 for s, sx, sy in srcs)
            if l.strip() not in out:
                print(f'# old {"(no Kafra of ours there)" if not near else "(differs)"}: {l.strip()}', file=sys.stderr)
