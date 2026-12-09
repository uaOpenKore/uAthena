#!/usr/bin/env python3
"""autoreg_txt_e2e.py <txt tree> <tmp dir>: the TXT login-server creates a male account for an unknown name
(S. 2026-12-09, same as sqlaudit/autoreg_e2e.py). Runs only <txt tree>/login-server in <tmp dir> with a copy of its
conf, an empty save/account.txt and login_port 16990 (allowed_regs 1 per 10 s).
 1 unknown name: accepted, a male account   2 same name again: one account   3 another password: code 1
 4 name_F: a female account                 5 a name under 4: refused, nothing created
 6 the registration limit: the 2nd new name in 10 s refused (code 3)"""
import os, shutil, socket, struct, subprocess, sys, time
tree, tmp = sys.argv[1], sys.argv[2]
PORT = 16990
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def fixed(s, n): return s.encode("latin-1")[:n].ljust(n, b"\0")
def recv(s, n):
    b = b""
    while len(b) < n:
        c = s.recv(n - len(b))
        if not c: raise ConnectionError("closed")
        b += c
    return b
def login(u, p):
    s = socket.create_connection(("127.0.0.1", PORT), timeout=10)
    try:
        s.sendall(struct.pack("<HI", 0x64, 20) + fixed(u, 24) + fixed(p, 24) + b"\0")
        cmd = struct.unpack("<H", recv(s, 2))[0]
        if cmd == 0x69: return "ok"
        if cmd == 0x6A: return "code=%d" % recv(s, 21)[0]
        if cmd == 0x81: return "ok" if recv(s, 1)[0] == 1 else "kicked"  # accepted, no char-server running
        return "unexpected 0x%04x" % cmd
    finally:
        s.close()
def accounts():
    time.sleep(0.5)
    rows = {}
    for l in open(os.path.join(tmp, "save", "account.txt"), errors="replace"):
        c = l.split("\t")
        if len(c) > 4 and c[0].isdigit(): rows[c[1]] = (c[2], c[4])
    return rows
shutil.rmtree(tmp, ignore_errors=True)
os.makedirs(os.path.join(tmp, "save")); os.makedirs(os.path.join(tmp, "log"))
shutil.copytree(os.path.join(tree, "conf"), os.path.join(tmp, "conf"))
shutil.copy(os.path.join(tree, "login-server"), tmp)
open(os.path.join(tmp, "save", "account.txt"), "w").close()
with open(os.path.join(tmp, "conf", "import", "login_conf.txt"), "a") as f:
    f.write("login_port: %d\nnew_account: yes\nallowed_regs: 1\ntime_allowed: 10\nsave_unknown_account: no\n" % PORT)
p = subprocess.Popen(["./login-server"], cwd=tmp, stdout=open(os.path.join(tmp, "login.out"), "w"), stderr=subprocess.STDOUT)
try:
    for _ in range(30):
        time.sleep(1)
        if "login-server is ready" in open(os.path.join(tmp, "login.out"), errors="replace").read(): break
    r = login("autoreg1", "pass1234"); a = accounts()
    check("1 unknown name: accepted, a male account", r == "ok" and a.get("autoreg1", ("", ""))[1] == "M", (r, a))
    time.sleep(11)
    r = login("autoreg1", "pass1234")
    check("2 the same name again: one account", r == "ok" and list(accounts()).count("autoreg1") == 1, r)
    r = login("autoreg1", "other999")
    check("3 another password: code 1, no new account", r == "code=1" and len(accounts()) == 1, (r, accounts()))
    r = login("autoreg2_F", "pass1234"); a = accounts()
    check("4 name_F: a female account 'autoreg2'", r == "ok" and a.get("autoreg2", ("", ""))[1] == "F", (r, a))
    time.sleep(11)
    r = login("ar1", "pass1234")
    check("5 a name under 4: refused, nothing created", r in ("code=0", "code=1") and "ar1" not in accounts(), r)
    r1 = login("autoreg3", "pass1234"); r2 = login("autoreg4x", "pass1234")
    check("6 the registration limit: the 2nd new name in 10 s refused (code 3)", r1 == "ok" and r2 == "code=3", (r1, r2))
finally:
    p.send_signal(2); time.sleep(2); p.kill()
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
