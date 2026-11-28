#!/usr/bin/env python3
"""loginasync_e2e.py <run dir> (via run_loginasync.sh: ipban + dynamic_pass_failure_ban on): the login-server's main
loop no longer waits on the DB for its logs and checks (S. 2026-11-28: "отдельные потоки на работу с бд - нужны, что
бы не тормозили главные циклы"). Another session holds a lock, the login must still answer within 3 s:
 1 `loginlog` locked (LOCK TABLES ... WRITE): a login answers; its 'login ok' row is written after the unlock
 2 the account's `login` row locked (SELECT ... FOR UPDATE): a login answers; lastlogin/logincount follow after it
 3 `ipbanlist` locked: a new connection logs in (the ban list is kept in memory)
 4 a ban row added to `ipbanlist` (as the web site would) refuses that address within ~70 s, its removal lets it in
 5 7 wrong passwords from 127.0.0.3 ban 127.0.0.3 at once (counted in memory, not read back from loginlog), the row
   reaches ipbanlist, 127.0.0.4 still logs in"""
import socket, struct, subprocess, sys, time
sys.path.insert(0, "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad/c1/e2e")
import rostub  # noqa: E402
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B"]
def sql(q): return subprocess.run(MYSQL + ["-e", q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
USER, PW = "user8", "heavypw8"
def ipn(a): b = [int(x) for x in a.split(".")]; return (b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3]

def login_from(src, user=USER, pw=PW, timeout=10):
    """Returns (result, seconds)."""
    t0 = time.time()
    try:
        s = socket.create_connection(("127.0.0.1", rostub.LOGIN_PORT), timeout=timeout, source_address=(src, 0))
    except OSError as e:
        return "connect %s" % e, time.time() - t0
    try:
        s.sendall(struct.pack("<HI", 0x64, 20) + rostub._fixed(user, 24) + rostub._fixed(pw, 24) + b"\0")
        dl = time.time() + timeout
        try:
            cmd = struct.unpack("<H", rostub._recv_exact(s, 2, dl))[0]
        except Exception as e:
            return "no answer (%s)" % type(e).__name__, time.time() - t0
        if cmd == 0x69: r = "ok"
        elif cmd == 0x6A: r = "refused code=%d" % rostub._recv_exact(s, 21, dl)[0]
        elif cmd == 0x81: r = "refused 0x81 code=%d" % rostub._recv_exact(s, 1, dl)[0]
        else: r = "unexpected 0x%04x" % cmd
        return r, time.time() - t0
    finally:
        s.close()

def hold(stmts, secs):
    """Run `stmts` in a session that then sleeps `secs` (keeping its locks); returns the Popen."""
    p = subprocess.Popen(MYSQL, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, text=True)
    p.stdin.write(stmts + "\nSELECT SLEEP(%d);\n" % secs); p.stdin.close()  # EOF: the client exits after the sleep
    time.sleep(1.5)  # the locks are taken
    return p

def wait_for(q, want, secs):
    end = time.time() + secs
    while time.time() < end:
        v = sql(q)
        if want(v): return v
        time.sleep(1)
    return sql(q)

def main():
    sql("DELETE FROM ipbanlist")
    sql("DELETE FROM loginlog WHERE ip BETWEEN %d AND %d" % (ipn("127.0.0.1"), ipn("127.0.0.9")))
    sql("UPDATE login SET user_pass='%s', state=0, ban_until=0 WHERE userid='%s'" % (PW, USER))
    r, t = login_from("127.0.0.2")
    check("0 baseline login", r == "ok", r)

    n0 = int(sql("SELECT COUNT(*) FROM loginlog WHERE user='%s' AND log='login ok'" % USER) or 0)
    p = hold("LOCK TABLES loginlog WRITE;", 15)
    r, t = login_from("127.0.0.2")
    check("1a loginlog locked: the login answers within 3 s", r == "ok" and t < 3, (r, round(t, 1)))
    p.wait()
    n1 = wait_for("SELECT COUNT(*) FROM loginlog WHERE user='%s' AND log='login ok'" % USER, lambda v: int(v or 0) > n0, 30)
    check("1b after the unlock its 'login ok' row is written", int(n1 or 0) > n0, (n0, n1))

    time.sleep(5)  # 1a's lastlogin update follows its log row in the queue
    c0 = int(sql("SELECT logincount FROM login WHERE userid='%s'" % USER))
    p = hold("SET SESSION innodb_lock_wait_timeout=60; BEGIN; SELECT account_id FROM login WHERE userid='%s' FOR UPDATE;" % USER, 15)
    r, t = login_from("127.0.0.2")
    check("2a the account row locked: the login answers within 3 s", r == "ok" and t < 3, (r, round(t, 1)))
    p.wait()
    c1 = wait_for("SELECT logincount FROM login WHERE userid='%s'" % USER, lambda v: int(v) > c0, 30)
    check("2b logincount follows after the unlock", int(c1) == c0 + 1, (c0, c1))

    p = hold("LOCK TABLES ipbanlist WRITE;", 15)
    r, t = login_from("127.0.0.5")
    check("3 ipbanlist locked: a new connection logs in within 3 s", r == "ok" and t < 3, (r, round(t, 1)))
    p.wait()

    sql("INSERT INTO ipbanlist (list, btime, rtime, reason) VALUES ('127.0.0.6', NOW(), NOW() + INTERVAL 1 DAY, 'e2e')")
    end = time.time() + 75; r = None
    while time.time() < end:
        r, t = login_from("127.0.0.6")
        if r != "ok": break
        time.sleep(3)
    check("4a a ban row added in the DB refuses 127.0.0.6", r is not None and r.startswith("refused"), r)
    sql("DELETE FROM ipbanlist WHERE list='127.0.0.6'")
    end = time.time() + 75
    while time.time() < end:
        r, t = login_from("127.0.0.6")
        if r == "ok": break
        time.sleep(3)
    check("4b its removal lets 127.0.0.6 in again", r == "ok", r)

    for i in range(7):
        login_from("127.0.0.3", USER, "wrongpw%d" % i)
    r, t = login_from("127.0.0.3")
    check("5a 7 wrong passwords: 127.0.0.3 is refused at once", r.startswith("refused"), r)
    bans = wait_for("SELECT list FROM ipbanlist", lambda v: "127.0.0.3" in v.split(), 30).split()
    check("5b the ban row is in ipbanlist (only that address)", bans == ["127.0.0.3"], bans)
    r, t = login_from("127.0.0.4")
    check("5c 127.0.0.4 (same /24) still logs in", r == "ok", r)

    sql("DELETE FROM ipbanlist")
    sql("DELETE FROM loginlog WHERE ip BETWEEN %d AND %d" % (ipn("127.0.0.1"), ipn("127.0.0.9")))
    print("ALL PASSED" if ok else "FAILED")
    sys.exit(0 if ok else 1)

if __name__ == "__main__":
    main()
