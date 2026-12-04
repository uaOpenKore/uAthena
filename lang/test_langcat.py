#!/usr/bin/env python3
"""test_langcat.py [path/to/tools/lang/langcat.py]: the translation catalog tool on a tiny server tree in a temp dir.
 1 catalog: mes / select / menu / template (+) strings with kind, place (file:line NPC) and flags (typed, fmt, color)
 2 export --missing lists only what the dictionary lacks
 3 import checks colour codes, printf specifiers, typed answers, cp1251; --apply writes the good rows only; it takes
   entries for one NPC / a female player ("Tester::text", "~f::text") of texts the scripts show
 4 a UTF-8 language's dictionary is written in UTF-8
 5 carry: a script line whose English changed keeps its translation (with a review comment); lines whose colour codes
   changed are left to translate anew"""
import os, subprocess, sys, tempfile
TOOL = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.environ.get(
    "LANGCAT", "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad/tick64/tools/lang/langcat.py"))
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def run(*a):
    p = subprocess.run([sys.executable, TOOL] + list(a), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return p.stdout
def w(p, s, enc="cp1251"):
    os.makedirs(os.path.dirname(p) or ".", exist_ok=True)
    open(p, "w", encoding=enc, newline="\n").write(s)
def rows(p):
    return [l.split("\t") for l in open(p, encoding="utf-8").read().split("\n")[1:] if l]

NPC_V1 = """prontera,150,150,4\tscript\tTester\t100,{
\tmes "[Tester]";
\tmes "Hello there, ^0000FFtraveller^000000!";
\tmes "You have " + .@n + " apples.";
\tswitch(select("Yes, please:No thanks")) {
\tcase 1:
\t\tmes "Say the password.";
\t\tinput .@p$;
\t\tif (.@p$ != "Open Sesame") close;
\t\tmes "Type ^FF0000Open Sesame^000000 to enter.";
\t\tclose;
\t}
\tmenu "Leave",L_End,"Stay",L_End;
\tmes "Old text that changes.";
\tmes "^0000FFBlue^000000 old line.";
L_End:
\tclose;
}
"""
NPC_V2 = NPC_V1.replace("Old text that changes.", "New text after the change.").replace(
    "^0000FFBlue^000000 old line.", "^FF0000Red^000000 new line.")

d = tempfile.mkdtemp(prefix="langcat_")
os.chdir(d)
w("src/map/script.c", 'static const struct { const char* code; bool cp1251; } lang_info[] = {\n\t{ NULL, false },\n'
  '\t{ "en", true },  { "uk", true },  { "ru", true },  { "de", false },\n};\n', "latin-1")
w("conf/map_athena.conf", "npc: npc/test.txt\n", "latin-1")
w("npc/test.txt", NPC_V1)
w("db/lang_ua.txt", "// dictionary\n[Tester]\t[Тестер]\nOld text that changes.\tСтарий текст.\n"
  "^0000FFBlue^000000 old line.\t^0000FFСиній^000000 старий рядок.\n")
w("db/lang_ru.txt", "// dictionary\n[Tester]\t[Тестер]\n")
subprocess.run("git init -q && git add -A && git -c user.email=t@t -c user.name=t commit -qm v1", shell=True, check=True)

run("catalog", "-o", "cat.tsv", "--langs", "uk,ru")
cat = {r[0]: r for r in rows("cat.tsv")}
check("1 mes with place and NPC", cat.get("[Tester]", [""] * 3)[1:3] == ["mes", "npc/test.txt:2 Tester"], cat.get("[Tester]"))
check("1 colour flag", cat.get("Hello there, ^0000FFtraveller^000000!", [""] * 5)[4] == "color")
check("1 template from +", cat.get("You have %s apples.", [""] * 5)[1:2] == ["tmpl"] and "fmt" in cat["You have %s apples."][4], cat.get("You have %s apples."))
check("1 select options split", cat.get("Yes, please", [""])[1:2] == ["menu"] and "No thanks" in cat)
check("1 menu options, labels skipped", "Leave" in cat and "Stay" in cat and "L_End" not in cat)
check("1 typed answer flagged", "typed" in cat.get("Type ^FF0000Open Sesame^000000 to enter.", [""] * 5)[4])
check("1 translations columns", cat["[Tester]"][5:7] == ["[Тестер]", "[Тестер]"], cat["[Tester]"])

run("export", "ru", "--missing", "-o", "ws.tsv")
ws = [r[0] for r in rows("ws.tsv")]
check("2 export --missing omits translated", "[Tester]" not in ws and "Say the password." in ws, ws)

w("ws.tsv", "en\twhere\tflags\tru\n"
  "Say the password.\t\t\tНазови пароль.\n"
  "Hello there, ^0000FFtraveller^000000!\t\t\tПривет, путник!\n"
  "You have %s apples.\t\t\tУ тебя есть яблоки.\n"
  "Type ^FF0000Open Sesame^000000 to enter.\t\t\tНаберите ^FF0000Сезам^000000, чтобы войти.\n"
  "Type ^FF0000Open Sesame^000000 to enter.\t\t\t\n"
  "Leave\t\t\tLeave ☃\n", "utf-8")
out = run("import", "ru", "ws.tsv", "--apply")
ru = open("db/lang_ru.txt", encoding="cp1251").read()
check("3 good row written", "Say the password.\tНазови пароль." in ru, out)
check("3 colour codes checked", "Привет, путник!" not in ru and "colour codes differ" in out, out)
check("3 printf specifiers checked", "У тебя есть яблоки." not in ru and "printf specifiers differ" in out, out)
check("3 typed answer checked", "Сезам" not in ru and "typed answer" in out, out)
check("3 cp1251 checked", "not encodable in cp1251" in out, out)
w("ws.tsv", "en\twhere\tflags\tru\nType ^FF0000Open Sesame^000000 to enter.\t\t\tНаберите ^FF0000Open Sesame^000000, чтобы войти.\n", "utf-8")
run("import", "ru", "ws.tsv", "--apply")
check("3 typed answer kept English: accepted", "Наберите ^FF0000Open Sesame^000000" in open("db/lang_ru.txt", encoding="cp1251").read())

w("ws.tsv", "en\twhere\tflags\tru\nTester::Say the password.\t\t\tТестер: назови пароль.\n"
  "~f::Say the password.\t\t\tНазови пароль, красавица.\nTester::~f::Ready\t\t\tГотова\n", "utf-8")
out = run("import", "ru", "ws.tsv", "--apply")
ru = open("db/lang_ru.txt", encoding="cp1251").read()
check("3 NPC and gender entries accepted", "Tester::Say the password.\tТестер: назови пароль." in ru and
      "~f::Say the password.\tНазови пароль, красавица." in ru, out)
check("3 NPC/gender entry of a text the scripts lack: rejected", "Tester::~f::Ready" not in ru and "not in the catalog" in out, out)

w("ws.tsv", "en\twhere\tflags\tde\nSay the password.\t\t\tSag das Passwort, Grüße.\n", "utf-8")
run("import", "de", "ws.tsv", "--apply")
check("4 UTF-8 dictionary", "Sag das Passwort, Grüße." in open("db/lang_de.txt", encoding="utf-8").read())

subprocess.run("git add -A && git -c user.email=t@t -c user.name=t commit -qm dicts", shell=True, check=True)
rev = subprocess.run(["git", "rev-parse", "HEAD"], stdout=subprocess.PIPE, text=True).stdout.strip()
w("npc/test.txt", NPC_V2)
out = run("carry", rev)
check("5 dry run writes nothing", "New text after the change." not in open("db/lang_ua.txt", encoding="cp1251").read(), out)
out = run("carry", rev, "--apply")
ua = open("db/lang_ua.txt", encoding="cp1251").read()
check("5 changed text carried with a review comment",
      "// carried " in ua and "from: Old text that changes." in ua and "New text after the change.\tСтарий текст." in ua, ua)
check("5 colour codes changed: not carried", "^FF0000Red^000000 new line." not in ua and "colour codes changed" in out, out)
check("5 old entry kept", "Old text that changes.\tСтарий текст." in ua)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
