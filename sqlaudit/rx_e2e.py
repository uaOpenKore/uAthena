#!/usr/bin/env python3
"""rx_e2e.py <run dir> [0|1]: the map-server's receive thread (socket_async_recv, S. 2026-11-29; design
map-rx-thread-design.md). The stand runs with socket_async_recv set to argv[2] (default 1) through
conf/import/battle_conf.txt; with 0 the same checks are the baseline of the old path.
 1 identity: 24 characters chat 25 numbered lines each while 8 others keep logging in and out (fd numbers reused);
   every own echo (0x8e) comes back in order, every line seen from a neighbour (0x8d) names its real sender
 2 split: a chat packet sent one byte at a time (50 ms apart) is answered
 3 data before EOF (K1): a chat line and the FIN in one segment - a neighbour still sees the line
 4 flood (K3): 150 name requests in a second keep the session, 260 close it with packet_flood in the attack log
   and the same head= as before (K4)
 5 garbage: 32 connections of random bytes - the server lives and a character still gets in
 6 the map-server stops cleanly with characters online ('Successfully terminated.', RX: buffers freed)"""
import os, random, socket, struct, subprocess, sys, threading, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import Stream, load_lengths, enter_map, chat  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MODE = int(sys.argv[2]) if len(sys.argv) > 2 else 1
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
L = load_lengths()
PW = "rxpw01"
BATTLE = os.path.join(run, "conf", "import", "battle_conf.txt")
battle0 = open(BATTLE).read()
def mapout(): return open(os.path.join(run, "map.out"), errors="replace").read()
def attacklog():
    p = os.path.join(run, "log", "attack-map1.log")
    return open(p, errors="replace").read() if os.path.exists(p) else ""

def ensure(u, n):
    # straight into the table: the _M registration allows one account per few seconds
    if sql("SELECT COUNT(*) FROM login WHERE userid='%s'" % u) == "0":
        sql("INSERT INTO login (userid, user_pass, sex, email) VALUES ('%s', '%s', 'M', 'a@a.com')" % (u, PW))

def enter(u, n):
    for k in range(15):
        try:
            return enter_map(u, PW, n, log=lambda *a: None)
        except Exception:
            time.sleep(1)
    raise RuntimeError("cannot enter " + n)

def quit(s):
    try: s.quit_game(wait=1)
    except Exception: pass

BOTS = [("rxbot%02d" % i, "RxBot%02d" % i) for i in range(24)]
CHURN = [("rxchu%02d" % i, "RxChu%02d" % i) for i in range(8)]
NLINES = 25

def bot_run(u, n, res, start_evt):
    s = enter(u, n)
    st = Stream(s.map_sock, L)
    got_own, got_seen, bad = [], 0, []
    list(st.packets(1))
    start_evt.wait()
    for k in range(1, NLINES + 1):
        chat(s.map_sock, n, "seq=%d from=%s" % (k, n))
        for pid, p in st.packets(0.05):
            if pid == 0x8E:
                got_own.append(p[4:].split(b"\0")[0].decode("latin-1"))
            elif pid == 0x8D:
                txt = p[8:].split(b"\0")[0].decode("latin-1")
                if " : seq=" in txt:
                    name, rest = txt.split(" : ", 1)
                    if ("from=" + name) not in rest:
                        bad.append(txt)
                    got_seen += 1
    for pid, p in st.packets(3):
        if pid == 0x8E:
            got_own.append(p[4:].split(b"\0")[0].decode("latin-1"))
        elif pid == 0x8D:
            txt = p[8:].split(b"\0")[0].decode("latin-1")
            if " : seq=" in txt:
                name, rest = txt.split(" : ", 1)
                if ("from=" + name) not in rest:
                    bad.append(txt)
                got_seen += 1
    quit(s)
    own = [t for t in got_own if " : seq=" in t]
    want = ["%s : seq=%d from=%s" % (n, k, n) for k in range(1, NLINES + 1)]
    res[n] = (own == want, got_seen, bad, own[:3])

def churn_run(u, n, stop, counter):
    while not stop.is_set():
        try:
            s = enter_map(u, PW, n, log=lambda *a: None)
            quit(s)
            counter[0] += 1
        except Exception:
            time.sleep(0.3)

try:
    srv("stop")
    open(BATTLE, "w").write(battle0 + "socket_async_recv: %d\nsocket_async_recv_debug: 1\npacket_flood_limit: 200\n" % MODE)
    srv("start"); time.sleep(6)
    for u, n in BOTS + CHURN:
        ensure(u, n)
    for u, n in BOTS + CHURN:  # first login creates the character
        if sql("SELECT COUNT(*) FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u) == "0":
            quit(enter(u, n))
    # all at the start point, next to each other
    srv("stop")
    sql("UPDATE `char` c JOIN login l USING(account_id) SET c.last_map='prontera', c.last_x=150, c.last_y=150 "
        "WHERE l.userid LIKE 'rxbot%%' OR l.userid LIKE 'rxchu%%' OR l.userid LIKE 'rxsolo%%'")
    srv("start"); time.sleep(6)
    mark = len(mapout())

    # 1 identity under fd churn
    res, start_evt, stop = {}, threading.Event(), threading.Event()
    counter = [0]
    th = [threading.Thread(target=bot_run, args=(u, n, res, start_evt)) for u, n in BOTS]
    ch = [threading.Thread(target=churn_run, args=(u, n, stop, counter)) for u, n in CHURN]
    for t in th: t.start()
    time.sleep(8)
    for t in ch: t.start()
    time.sleep(2)
    start_evt.set()
    for t in th: t.join(180)
    stop.set()
    for t in ch: t.join(60)
    in_order = all(v[0] for v in res.values()) and len(res) == len(BOTS)
    bad = [b for v in res.values() for b in v[2]]
    seen = sum(v[1] for v in res.values())
    check("1 identity: %d characters x %d lines, own echoes in order, %d neighbour lines all from their real sender, %d churn logins"
          % (len(res), NLINES, seen, counter[0]), in_order and not bad and seen > 0 and counter[0] > 10,
          ([k for k, v in res.items() if not v[0]][:3], [res[k][3] for k in list(res)[:1]], bad[:3]))

    # 2 split byte by byte
    ensure("rxsolo01", "RxSolo01")
    s = enter("rxsolo01", "RxSolo01"); st = Stream(s.map_sock, L); list(st.packets(1))
    msg = ("RxSolo01 : split test").encode() + b"\0"
    pkt = struct.pack("<HH", 0xF3, 4 + len(msg)) + msg
    for b in pkt:
        s.map_sock.sendall(bytes([b])); time.sleep(0.05)
    echo = [p[4:].split(b"\0")[0].decode("latin-1") for pid, p in st.packets(3) if pid == 0x8E]
    check("2 a chat packet sent one byte at a time is answered", "RxSolo01 : split test" in echo, echo)

    # 3 data before EOF: a neighbour sees the last line
    ensure("rxsolo02", "RxSolo02")
    if sql("SELECT COUNT(*) FROM `char` c JOIN login l USING(account_id) WHERE l.userid='rxsolo02'") == "0":
        quit(enter("rxsolo02", "RxSolo02"))
    s2 = enter("rxsolo02", "RxSolo02"); st2 = Stream(s2.map_sock, L); list(st2.packets(1)); list(st.packets(1))
    msg = ("RxSolo02 : last words").encode() + b"\0"
    s2.map_sock.sendall(struct.pack("<HH", 0xF3, 4 + len(msg)) + msg)
    s2.map_sock.shutdown(socket.SHUT_WR); s2.map_sock.close()
    seen_last = [p[8:].split(b"\0")[0].decode("latin-1") for pid, p in st.packets(4) if pid == 0x8D]
    check("3 data before EOF: a chat line sent with the FIN is still seen by a neighbour", "RxSolo02 : last words" in seen_last, seen_last)
    quit(s)
    time.sleep(2)

    # 4 flood: 150 in a second live, 260 are closed
    a0 = len(attacklog())
    s = enter("rxsolo01", "RxSolo01"); st = Stream(s.map_sock, L); list(st.packets(1))
    for k in range(150):
        s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), 150000 + k))
    time.sleep(1.5)
    alive = True
    try:
        chat(s.map_sock, "RxSolo01", "still here")
        alive = any(pid == 0x8E for pid, p in st.packets(2))
    except OSError:
        alive = False
    check("4a 150 packets in a second: the session lives", alive)
    for k in range(260):
        try: s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), 150000 + k))
        except OSError: break
    time.sleep(3)
    closed = False
    try:
        s.map_sock.sendall(struct.pack("<H5sI", 0x8c, bytes(5), 150000))
        closed = not any(True for _ in st.packets(2))
    except OSError:
        closed = True
    al = attacklog()[a0:]
    fl = [l for l in al.splitlines() if "packet_flood" in l and "RxSolo01" in l]
    check("4b 260 packets in a second: closed, packet_flood with head= in the attack log", closed and fl and "head=8c 00" in fl[-1], (closed, fl[-1:] if fl else al[-300:]))
    quit(s)
    time.sleep(2)

    # 5 garbage
    socks = []
    for k in range(32):
        try:
            g = socket.create_connection(("127.0.0.1", rostub.MAP_PORT), timeout=3)
            g.sendall(bytes(random.getrandbits(8) for _ in range(random.randint(1, 3000))))
            socks.append(g)
        except OSError:
            pass
    time.sleep(3)
    for g in socks:
        try: g.close()
        except OSError: pass
    try:
        s = enter("rxsolo01", "RxSolo01"); quit(s); entered = True
    except Exception as e:
        entered = repr(e)
    check("5 32 connections of random bytes: the server lives, a character gets in", entered is True, entered)

    # 6 stop with characters online
    holders = [enter(u, n) for u, n in BOTS[:6]]
    m2 = len(mapout())
    srv("stop")
    out = mapout()[m2:]
    clean = "Successfully terminated." in out and "not freed" not in out and "did not stop" not in out
    if MODE:
        clean = clean and "receive thread stopped" in out
    check("6 the map-server stops cleanly with characters online", clean, out[-400:])
    errs = [l for l in mapout()[mark:].splitlines() if "[Error]" in l and ("RXMETRIC" in l or "rx_" in l or "receive" in l)]
    check("7 no receive-thread errors in the map-server output", not errs, errs[:3])
finally:
    srv("stop")
    open(BATTLE, "w").write(battle0)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
