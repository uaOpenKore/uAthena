#!/usr/bin/env python3
"""NPC dialog translation catalog (see tools/lang/README.md).

The English text stays the dictionary key (db/lang_<code>.txt, "<English><TAB><translation>", \\t \\n \\\\ escaped;
Ukrainian is db/lang_ua.txt). This tool reads every string the server can translate and works on the dictionaries:

  langcat.py catalog [-o FILE] [--langs uk,ru]   every translatable string: en, kind, where, count, flags (+ the
                                                 translations of the given languages), UTF-8 TSV
  langcat.py export CODE [-o FILE] [--missing]   a worksheet for one language: en, where, flags, translation
  langcat.py import CODE FILE [--apply]          the worksheet's translations into the dictionary, checked
  langcat.py carry OLD_REV [--apply]             translations follow English text the scripts changed since OLD_REV
  langcat.py stat                                per language: entries, and how many catalog strings they cover

A key can also be "<NPC unique name>::<text>", "~f::<text>" (a female player) or "<NPC unique name>::~f::<text>":
an entry for one NPC and / or gender (Ukrainian/Russian verbs agree with the player's gender); import takes them too.
Kinds: mes (a dialog line), menu (a select / prompt / menu option), tmpl (a line or option built with +, matched as a
"...%s..." template), sys (the server's own chat lines: conf/msg_athena.conf, conf/help*.txt, @command replies).
Flags: typed (holds an answer the player must TYPE back -- keep it English), fmt (printf specifiers), color (^RRGGBB),
name (an item / monster name: the game shows it in English, no entry needed).
Run from the server root (the directory with conf/, npc/, db/)."""
import argparse, collections, datetime, difflib, os, re, subprocess, sys

LIT = r'"((?:[^"\\]|\\.)*)"'
CYR = re.compile("[\u0400-\u04ff]")
COLOR = re.compile(r"\^[0-9A-Fa-f]{6}")
SPEC = re.compile(r"%(?:%|[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z)?[diouxXeEfgGcspu])")


# ---------------------------------------------------------------------------------------------- languages, dictionaries
def languages():
    """[(code, cp1251)] in the map-server's fixed order (src/map/script.c lang_info), English excluded."""
    src = open("src/map/script.c", encoding="latin-1").read()
    m = re.search(r"lang_info\[\]\s*=\s*\{(.*?)\};", src, re.S)
    return [(c, b == "true") for c, b in re.findall(r'\{\s*"(\w+)",\s*(true|false)\s*\}', m.group(1)) if c != "en"]


def lang_table():
    return dict(languages())


def dict_path(code):
    return os.path.join("db", "lang_%s.txt" % ("ua" if code == "uk" else code))


def esc(s):
    return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n")


def unesc(s):
    return re.sub(r"\\([tn\\])", lambda m: {"t": "\t", "n": "\n", "\\": "\\"}[m.group(1)], s)


def read_dict(code):
    """{en: translation} (the first entry for a text wins, like the server)."""
    d, p = {}, dict_path(code)
    if not os.path.exists(p):
        return d
    enc = "cp1251" if lang_table().get(code, True) else "utf-8"
    for line in open(p, encoding=enc, errors="replace"):
        line = line.rstrip("\r\n")
        if not line or line.startswith("//") or "\t" not in line:
            continue
        en, tr = line.split("\t", 1)
        en, tr = unesc(en), unesc(tr)
        if en and tr and en not in d:
            d[en] = tr
    return d


def write_entries(code, entries, replace):
    """Appends {en: tr} to the dictionary; en already there are rewritten in place when replace, else skipped.
    entries: [(en, tr, comment or None)]."""
    p = dict_path(code)
    enc = "cp1251" if lang_table().get(code, True) else "utf-8"
    lines = open(p, encoding=enc).read().split("\n") if os.path.exists(p) else [
        "// [lang] NPC dialog dictionary (%s): <English text><TAB><translation>, one per line, %s; \\t \\n \\\\ escaped."
        % (code, enc)]
    if lines and lines[-1] == "":
        lines.pop()
    at = {}
    for i, l in enumerate(lines):
        if "\t" in l and not l.startswith("//"):
            at.setdefault(unesc(l.split("\t", 1)[0]), i)
    added = 0
    for en, tr, comment in entries:
        row = esc(en) + "\t" + esc(tr)
        if en in at:
            if replace:
                lines[at[en]] = row
                added += 1
            continue
        if comment:
            lines.append("// " + comment.replace("\n", " "))
        lines.append(row)
        at[en] = len(lines) - 1
        added += 1
    open(p, "w", encoding=enc, newline="\n").write("\n".join(lines) + "\n")
    return added


# ------------------------------------------------------------------------------------------------------------- scripts
def conf_files(p, seen=None):
    seen = seen if seen is not None else set()
    out = []
    if p in seen or not os.path.exists(p):
        return out
    seen.add(p)
    for line in open(p, encoding="latin-1"):
        line = line.split("//")[0].strip()
        m = re.match(r"npc:\s*(\S+)", line)
        if m:
            out.append(m.group(1))
        m = re.match(r"import:\s*(\S+)", line)
        if m:
            out += conf_files(m.group(1), seen)
    return out


def npc_files():
    """The NPC files the map-server loads (conf/map_athena.conf and its imports, minus delnpc)."""
    files = conf_files("conf/map_athena.conf")
    dels = set()
    for line in open("conf/map_athena.conf", encoding="latin-1"):
        m = re.match(r"delnpc:\s*(\S+)", line.strip())
        if m:
            dels.add(m.group(1))
    return [f for f in dict.fromkeys(files) if f not in dels and os.path.exists(f)]


def split_top(expr, sep):
    """Pieces of a script expression split on sep at depth 0 (outside strings and brackets)."""
    out, cur, dep, i, q = [], "", 0, 0, False
    while i < len(expr):
        c = expr[i]
        if q:
            cur += c
            if c == "\\" and i + 1 < len(expr):
                cur += expr[i + 1]
                i += 1
            elif c == '"':
                q = False
        elif c == '"':
            q = True
            cur += c
        elif c in "([":
            dep += 1
            cur += c
        elif c in ")]":
            dep -= 1
            cur += c
        elif c == sep and dep == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += c
        i += 1
    out.append(cur.strip())
    return out


def literal(expr):
    m = re.match("^" + LIT + "$", expr)
    return m.group(1).replace('\\"', '"') if m else None


def template(expr):
    """'"a" + x + "b"' -> 'a%sb' (literal % -> %%), None if it is not a sum of literals and simple values."""
    parts = split_top(expr, "+")
    if len(parts) < 2 or any(not p for p in parts):
        return None
    out, lits, prev = [], 0, False
    for p in parts:
        s = literal(p)
        if s is not None:
            out.append(s.replace("%", "%%"))
            lits += 1
            prev = False
        else:
            if '"' in p and not re.match(r"^[\w.$@'#]+\(.*\)$", p):
                return None
            if not prev:
                out.append("%s")
            prev = True
    return "".join(out) if lits else None


def stmt_args(text, start):
    """The text from start to the ';' that ends the statement on this line (outside strings)."""
    i, q = start, False
    while i < len(text):
        c = text[i]
        if q:
            if c == "\\":
                i += 1
            elif c == '"':
                q = False
        elif c == '"':
            q = True
        elif c == ";":
            return text[start:i]
        elif c == "\n":
            return None
        i += 1
    return None


def call_args(text, start):
    """The text from start (just after a '(') to its matching ')' on this line, or None."""
    i, q, dep = start, False, 1
    while i < len(text):
        c = text[i]
        if q:
            if c == "\\":
                i += 1
            elif c == '"':
                q = False
        elif c == '"':
            q = True
        elif c == "(":
            dep += 1
        elif c == ")":
            dep -= 1
            if dep == 0:
                return text[start:i]
        i += 1
    return None


def wanted(s, kind):
    """Text worth an entry: English letters, no Cyrillic (the scripts' own Ukrainian branches); a template needs 3
    letters besides its codes and placeholders (an "Oh, %s!" is left as it is)."""
    if s is None or CYR.search(s) or not re.search("[A-Za-z]", s):
        return False
    return kind != "tmpl" or sum(c.isalpha() for c in COLOR.sub("", s.replace("%s", ""))) >= 3


def extract(text, path):
    """[(en, kind, lineno, npc)] of a script file, in order."""
    out, npc = [], ""
    for no, line in enumerate(text.split("\n"), 1):
        cols = line.split("\t")
        if len(cols) >= 3 and (cols[1] == "script" or cols[1].startswith("duplicate(")):
            npc = cols[2]
        if line.lstrip().startswith("//"):
            continue

        def add(s, kind):
            if wanted(s, kind):
                out.append((s, kind, no, npc))

        for m in re.finditer(r"\bmes\s+", line):
            a = stmt_args(line, m.end())
            if a is None:
                continue
            a = a.strip()
            s = literal(a)
            if s is not None:
                add(s, "mes")
            elif "+" in a:
                add(template(a), "tmpl")
        for m in re.finditer(r"\b(?:select|prompt)\s*\(", line):
            a = call_args(line, m.end())
            if a is None:
                continue
            for arg in split_top(a, ","):
                s = literal(arg)
                kind = "menu"
                if s is None and "+" in arg:
                    s, kind = template(arg), "tmpl"
                if s is not None:
                    for opt in s.split(":"):
                        add(opt, kind)
        m = re.search(r"\bmenu\s+(.*);", line)
        if m:
            for arg in split_top(m.group(1), ",")[0::2]:
                s = literal(arg)
                kind = "menu"
                if s is None and "+" in arg:
                    s, kind = template(arg), "tmpl"
                if s is not None:
                    for opt in s.split(":"):
                        add(opt, kind)
    return out


def typed_answers(text):
    """Literals a script compares an input string variable with: the player types them, they must stay English."""
    found = set()
    for v in set(re.findall(r"\binput\s+([.@$]*\w+\$)", text)):
        ev = re.escape(v)
        found.update(re.findall(ev + r"\s*[!=]=\s*" + LIT, text))
        found.update(re.findall(LIT + r"\s*[!=]=\s*" + ev, text))
        for w in re.findall(ev + r"\s*[!=]=\s*([.@$]*\w+\$)", text):
            found.update(re.findall(r"\bset\s+" + re.escape(w) + r"\s*,\s*" + LIT, text))
    return {s for s in found if sum(c.isalpha() for c in s) >= 3}


def sys_lines():
    """The server's own chat lines: [(text, where)]."""
    out = []
    if os.path.exists("conf/msg_athena.conf"):
        for no, line in enumerate(open("conf/msg_athena.conf", encoding="cp1251"), 1):
            m = re.match(r"^(\d+):\s?(.*)$", line.rstrip("\r\n"))
            if m:
                out.append((m.group(2), "conf/msg_athena.conf:%d" % no))
    for h in ("help.txt", "help2.txt"):
        p = os.path.join("conf", h)
        if os.path.exists(p):
            for no, line in enumerate(open(p, encoding="cp1251"), 1):
                m = re.match(r"^\s*\d+:(.*)$", line.rstrip("\r\n"))
                if m and not line.startswith("//"):
                    out.append((m.group(1), "%s:%d" % (p, no)))
    cstr = lambda s: re.sub(r"\\(.)", lambda m: {"n": "\n", "t": "\t"}.get(m.group(1), m.group(1)), s)
    pats = [r"clif_displaymessage\s*\([^,()]+,\s*" + LIT, r"clif_disp_onlyself\s*\([^,()]+,\s*" + LIT,
            r"\bsprintf\s*\(\s*(?:atcmd_output|output|temp|tmp_output|message)\s*,\s*" + LIT,
            r"\bsnprintf\s*\(\s*(?:atcmd_output|output|temp|tmp_output|message)\s*,[^,]+,\s*" + LIT]
    for c in ("atcommand.c", "charcommand.c"):
        p = os.path.join("src/map", c)
        if not os.path.exists(p):
            continue
        src = open(p, encoding="latin-1").read()
        for pat in pats:
            for m in re.finditer(pat, src):
                t = cstr(m.group(1))
                if not re.match(r"\s*(SELECT|INSERT|UPDATE|DELETE|REPLACE)\b", t):
                    out.append((t, "%s:%d" % (p, src.count("\n", 0, m.start()) + 1)))
    return [(t, w) for t, w in out if sum(c.isalpha() for c in t) >= 3]


def proper_names():
    names = set()
    for f in ("item_db.txt", "item_db2.txt", "mob_db.txt", "mob_db2.txt"):
        p = os.path.join("db", f)
        if not os.path.exists(p):
            continue
        for line in open(p, encoding="latin-1"):
            c = line.split(",")
            if len(c) > 3 and c[0].strip().isdigit():
                names.add(c[2].strip())
                if f.startswith("mob"):
                    names.add(c[3].strip())
    return names


Entry = collections.namedtuple("Entry", "en kind where count flags")
TYPED = {}     # the typed answers catalog() found -> the files that ask for them
EN_FILES = {}  # catalog text -> the files that show it


def answers_in(en):
    """The typed answers (as the script writes them) that en holds: a long one anywhere in it; a short one (a word
    like "Cancel") only when en is the whole answer and shown by a script that asks for it -- elsewhere the same word
    is just a menu option."""
    plain = COLOR.sub("", en).lower()
    files = EN_FILES.get(en, set())
    return [a for a, af in TYPED.items() if (len(a) >= 10 and a.lower() in plain) or
            (a.lower() == plain.strip(" *.-'\"") and (len(a) >= 10 or af & files))]


def catalog():
    """{en: Entry} of every translatable string, scripts first (load order), then the system lines."""
    cat = collections.OrderedDict()
    typed = collections.defaultdict(set)
    EN_FILES.clear()
    names = proper_names()
    for f in npc_files():
        text = open(f, encoding="cp1251", errors="replace").read()
        for a in typed_answers(text):
            typed[a].add(f)
        for en, kind, no, npc in extract(text, f):
            EN_FILES.setdefault(en, set()).add(f)
            if en in cat:
                cat[en] = cat[en]._replace(count=cat[en].count + 1)
            else:
                cat[en] = Entry(en, kind, "%s:%d %s" % (f, no, npc), 1, "")
    for t, w in sys_lines():
        if t not in cat:
            cat[t] = Entry(t, "sys", w, 1, "")
    TYPED.clear()
    TYPED.update(typed)
    for en, e in cat.items():
        fl = []
        if answers_in(en):
            fl.append("typed")
        if (e.kind in ("sys", "tmpl")) and SPEC.search(en):
            fl.append("fmt")
        if COLOR.search(en):
            fl.append("color")
        if en in names:
            fl.append("name")
        cat[en] = e._replace(flags=",".join(fl))
    return cat


# -------------------------------------------------------------------------------------------------------------- checks
def problems(en, tr, code, flags):
    """Why tr can't be the translation of en (empty list = fine)."""
    why = []
    if COLOR.findall(en) != COLOR.findall(tr):
        why.append("colour codes differ")
    if "fmt" in flags.split(",") and [s for s in SPEC.findall(en) if s != "%%"] != [s for s in SPEC.findall(tr) if s != "%%"]:
        why.append("printf specifiers differ")
    lost = [x for x in answers_in(en) if x.lower() not in tr.lower()] if "typed" in flags.split(",") else []
    if lost:
        why.append("typed answer not kept in English: " + ", ".join(lost))
    if lang_table().get(code, True):
        try:
            tr.encode("cp1251")
        except UnicodeEncodeError:
            why.append("not encodable in cp1251")
    return why


# ------------------------------------------------------------------------------------------------------------ commands
def tsv(cells):
    return "\t".join(esc(c) for c in cells)


def cmd_catalog(a):
    cat = catalog()
    langs = [c for c in a.langs.split(",") if c] if a.langs else []
    dicts = {c: read_dict(c) for c in langs}
    with open(a.o, "w", encoding="utf-8", newline="\n") as f:
        f.write(tsv(["en", "kind", "where", "count", "flags"] + langs) + "\n")
        for e in cat.values():
            f.write(tsv([e.en, e.kind, e.where, str(e.count), e.flags] + [dicts[c].get(e.en, "") for c in langs]) + "\n")
    print("%d strings -> %s" % (len(cat), a.o))


def cmd_export(a):
    if a.code not in lang_table():
        sys.exit("unknown language %s" % a.code)
    cat, d = catalog(), read_dict(a.code)
    n = 0
    with open(a.o, "w", encoding="utf-8", newline="\n") as f:
        f.write(tsv(["en", "where", "flags", a.code]) + "\n")
        for e in cat.values():
            if "name" in e.flags.split(","):
                continue
            if a.missing and e.en in d:
                continue
            f.write(tsv([e.en, e.where, e.flags, d.get(e.en, "")]) + "\n")
            n += 1
    print("%d rows -> %s" % (n, a.o))


def cmd_import(a):
    if a.code not in lang_table():
        sys.exit("unknown language %s" % a.code)
    cat, d = catalog(), read_dict(a.code)
    ok, bad = [], []
    rows = open(a.file, encoding="utf-8").read().split("\n")
    head = rows[0].split("\t")
    col = head.index(a.code) if a.code in head else 3
    for no, row in enumerate(rows[1:], 2):
        c = row.split("\t")
        if len(c) <= col:
            continue
        en, tr = unesc(c[0]), unesc(c[col])
        if not tr or d.get(en) == tr:
            continue
        base = base_text(en)
        if base not in cat:
            bad.append((no, en, ["not in the catalog (the scripts don't show this text)"]))
            continue
        why = problems(base, tr, a.code, cat[base].flags)
        (bad.append((no, en, why)) if why else ok.append((en, tr, None)))
    for no, en, why in bad:
        print("line %d rejected: %s -- %s" % (no, "; ".join(why), en[:70]))
    if a.apply:
        n = write_entries(a.code, ok, replace=True)
        print("%d written to %s, %d rejected" % (n, dict_path(a.code), len(bad)))
    else:
        print("%d would be written, %d rejected (--apply writes)" % (len(ok), len(bad)))


def base_text(key):
    """The English text of a dictionary key: "<NPC>::~f::text", "<NPC>::text" and "~f::text" are entries for one NPC
    (its unique name) and / or a female player; the map-server tries them before the plain text."""
    m = re.match(r"^(?:[^:\t]+::)?(?:~f::)?(.*)$", key, re.S) if "::" in key else None
    return m.group(1) if m else key


def git(*args):
    return subprocess.run(["git"] + list(args), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True).stdout


def cmd_carry(a):
    """Pairs each changed script's strings at OLD_REV with today's by position (difflib on the sequence); a string
    whose English changed keeps its translations: every dictionary that has the old text and not the new one gets the
    new text with the old translation, after a "// carried ... from: <old English>" comment line to review."""
    names = git("diff", "--name-only", a.old_rev, "--", "npc").decode().split()
    langs = [c for c, _ in languages() if os.path.exists(dict_path(c))]
    dicts = {c: read_dict(c) for c in langs}
    pairs = []
    for f in names:
        if not f.endswith(".txt") or not os.path.exists(f):
            continue
        try:
            old = git("show", "%s:%s" % (a.old_rev, f)).decode("cp1251", "replace")
        except subprocess.CalledProcessError:
            continue  # a new file
        new = open(f, encoding="cp1251", errors="replace").read()
        o, n = extract(old, f), extract(new, f)
        sm = difflib.SequenceMatcher(None, [x[0] for x in o], [x[0] for x in n], autojunk=False)
        for tag, i1, i2, j1, j2 in sm.get_opcodes():
            if tag != "replace":
                continue
            for k in range(min(i2 - i1, j2 - j1)):
                oe, ne = o[i1 + k], n[j1 + k]
                if oe[1] == ne[1] and oe[0] != ne[0]:
                    pairs.append((oe[0], ne[0], "%s:%d" % (f, ne[2])))
    today = datetime.date.today().isoformat()
    todo = collections.defaultdict(list)
    for old_en, new_en, where in pairs:
        for c in langs:
            tr = dicts[c].get(old_en)
            if tr is None or new_en in dicts[c]:
                continue
            if COLOR.findall(old_en) != COLOR.findall(new_en):
                print("%s: %s -- colour codes changed, translate anew: %s" % (c, where, new_en[:60]))
                continue
            todo[c].append((new_en, tr, "carried %s from: %s" % (today, esc(old_en))))
            dicts[c][new_en] = tr
    for c, rows in todo.items():
        for new_en, tr, _ in rows:
            print("%s: %s" % (c, new_en[:70]))
        if a.apply:
            write_entries(c, rows, replace=False)
    print("%d changed strings, %d translations %s" % (
        len(pairs), sum(len(r) for r in todo.values()), "carried" if a.apply else "to carry (--apply writes)"))


def cmd_stat(a):
    cat = catalog()
    need = [e.en for e in cat.values() if "name" not in e.flags.split(",")]
    print("%d strings in the catalog (%d without item / monster names)" % (len(cat), len(need)))
    for c, cp in languages():
        d = read_dict(c)
        if d:
            print("  %-6s %-6s %7d entries, %7d / %d catalog strings" % (
                c, "cp1251" if cp else "utf-8", len(d), sum(1 for en in need if en in d), len(need)))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    s = p.add_subparsers(dest="cmd", required=True)
    c = s.add_parser("catalog"); c.add_argument("-o", default="lang_catalog.tsv"); c.add_argument("--langs", default="")
    c = s.add_parser("export"); c.add_argument("code"); c.add_argument("-o", default=None); c.add_argument("--missing", action="store_true")
    c = s.add_parser("import"); c.add_argument("code"); c.add_argument("file"); c.add_argument("--apply", action="store_true")
    c = s.add_parser("carry"); c.add_argument("old_rev"); c.add_argument("--apply", action="store_true")
    s.add_parser("stat")
    a = p.parse_args()
    if a.cmd == "export" and a.o is None:
        a.o = "lang_%s_worksheet.tsv" % a.code
    {"catalog": cmd_catalog, "export": cmd_export, "import": cmd_import, "carry": cmd_carry, "stat": cmd_stat}[a.cmd](a)


if __name__ == "__main__":
    main()
