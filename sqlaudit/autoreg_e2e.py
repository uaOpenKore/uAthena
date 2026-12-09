#!/usr/bin/env python3
"""autoreg_e2e.py <run dir>: an unknown login name creates the account (S. 2026-12-09: new players from India and
Brunei typed their name without _m/_f, got "Unregistered ID" 10 times and left). Only the login-server of the run dir
is started. Env: STAND_PORTS=login,char,map  MYSQL_FROM_CONF=1 (DB credentials from the run's inter_athena.conf).
 1 an unknown name + password: logged in, a new MALE account with that password
 2 the same name again: the same account (no second row)
 3 the same name with another password: refused as an incorrect password, no new account
 4 name_F still creates a FEMALE account named "name"
 5 a name shorter than 4 characters: refused as before (Unregistered ID / hide_unknown_account), nothing created
 6 the registration limit (allowed_regs per time_allowed) also holds for the new way: refused (code 3)
"""
import os, socket, struct, subprocess, sys, time
sys.path.insert(0, "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad/c1/e2e")
import rostub  # noqa: E402
run = sys.argv[1]
if os.environ.get("STAND_PORTS"):
    rostub.LOGIN_PORT, rostub.CHAR_PORT, rostub.MAP_PORT = map(int, os.environ["STAND_PORTS"].split(","))
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok"]
if os.environ.get("MYSQL_FROM_CONF"):
    c = dict(l.split(":", 1) for l in open(os.path.join(run, "conf", "inter_athena.conf")) if ":" in l and not l.startswith("//"))
    g = lambda k: c[k].strip()
    MYSQL = ["mysql", "--no-defaults", "-h" + g("login_server_ip"), "-P" + g("login_server_port"), "-u" + g("login_server_id"),
             "-p" + g("login_server_pw"), g("login_server_db")]
def sql(q): return subprocess.run(MYSQL + ["-N", "-B", "-e", q], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True).stdout.strip()
ok = True
def check(n, cnd, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if cnd else "FAIL", n, ("  [%s]" % (d,)) if d and not cnd else ""), flush=True); ok = ok and cnd
def login(user, pw):
    s = socket.create_connection(("127.0.0.1", rostub.LOGIN_PORT), timeout=10)
    try:
        s.sendall(struct.pack("<HI", 0x64, 20) + rostub._fixed(user, 24) + rostub._fixed(pw, 24) + b"\0")
        dl = time.time() + 10
        cmd = struct.unpack("<H", rostub._recv_exact(s, 2, dl))[0]
        if cmd == 0x69: return "ok"
        if cmd == 0x6A: return "code=%d" % rostub._recv_exact(s, 21, dl)[0]
        if cmd == 0x81:  # accepted, but only the login-server runs: "server closed" instead of the server list
            return "ok" if rostub._recv_exact(s, 1, dl)[0] == 1 else "kicked"
        return "unexpected 0x%04x" % cmd
    finally:
        s.close()
NAMES = ("autoreg1", "autoreg2", "autoreg3", "ar1")
def clean(): sql("DELETE FROM login WHERE userid IN (%s)" % ",".join("'%s'" % n for n in NAMES))
def row(n): return sql("SELECT sex, user_pass FROM login WHERE userid='%s'" % n)
proc = None
try:
    clean()
    proc = subprocess.Popen(["./login-server_sql"], cwd=run, stdout=open(os.path.join(run, "login.out"), "w"), stderr=subprocess.STDOUT)
    for _ in range(60):
        time.sleep(1)
        if "login-server is ready" in open(os.path.join(run, "login.out"), errors="replace").read(): break
    r = login("autoreg1", "pass1234")
    check("1 unknown name: logged in, a male account with that password", r == "ok" and row("autoreg1") == "M\tpass1234", (r, row("autoreg1")))
    time.sleep(11)  # allowed_regs 1 per 10 s on the stand
    r = login("autoreg1", "pass1234")
    check("2 the same name again: the same account", r == "ok" and sql("SELECT COUNT(*) FROM login WHERE userid='autoreg1'") == "1", r)
    r = login("autoreg1", "other999")
    check("3 another password: incorrect password, no new account", r == "code=1" and
          sql("SELECT COUNT(*) FROM login WHERE userid LIKE 'autoreg1%'") == "1", r)
    r = login("autoreg2_F", "pass1234")
    check("4 name_F: a female account 'autoreg2'", r == "ok" and row("autoreg2") == "F\tpass1234", (r, row("autoreg2")))
    time.sleep(11)
    r = login("ar1", "pass1234")
    check("5 a name under 4 characters: refused like an unknown name, nothing created", r in ("code=0", "code=1") and row("ar1") == "", (r, row("ar1")))
    r1 = login("autoreg3", "pass1234")
    r2 = login("autoreg4x", "pass1234")
    check("6 the registration limit holds: the 2nd new name in 10 s refused (code 3)", r1 == "ok" and r2 == "code=3", (r1, r2))
    sql("DELETE FROM login WHERE userid='autoreg4x'")
finally:
    if proc:
        proc.send_signal(2); time.sleep(2); proc.kill()
    clean()
print("ALL PASSED" if ok else "FAILED")
