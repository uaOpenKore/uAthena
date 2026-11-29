#!/usr/bin/env python3
"""loginsplit_e2e.py <run dir> [0|1]: a map login packet that arrives in two TCP pieces is waited for, not rejected
(found 29.11 while building the receive thread: clif_guess_PacketVer answered "unknown packet version" and closed
the connection as soon as the first piece was there - a player on a bad line got "rejected from server").
argv[2] = socket_async_recv for the run (default 0).
 1 the 26-byte map login sent as 10 + 16 bytes 300 ms apart: the character enters the map (0x73)
 2 a whole login packet still enters at once (no change for the usual case)
 3 garbage that starts like a login packet and never completes is still closed (by the idle timeout or the full
   buffer), not kept forever: checked as 'no character entered' within 5 s"""
import os, socket, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import enter_map  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
MODE = int(sys.argv[2]) if len(sys.argv) > 2 else 0
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-P13306", "-uroot", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
BATTLE = os.path.join(run, "conf", "import", "battle_conf.txt")
battle0 = open(BATTLE).read()
U, N, PW = "rxsplit1", "RxSplit1", "rxpw01"

def to_select():
    for k in range(15):
        try:
            s = rostub.Session(U, PW, log=lambda *a: None); s.login(); break
        except RuntimeError:
            time.sleep(1)
    s.char_enter(); s.select_char(0)
    return s

def login_packet(s):
    return (struct.pack("<H", 0x9b) + b"\x39\x33" + struct.pack("<I", s.aid) + b"\x65" + struct.pack("<I", s.cid)
            + b"\x37\x33\x36\x64" + struct.pack("<I", s.lid1) + struct.pack("<I", int(time.time() * 1000) & 0xFFFFFFFF)
            + bytes([s.sex or 0]))

def answer(sock, secs=8):
    sock.settimeout(secs)
    try:
        b = b""
        while len(b) < 6:
            d = sock.recv(64)
            if not d: break
            b += d
        if len(b) >= 6 and struct.unpack_from("<H", b, 4)[0] == 0x73: return "entered"
        if len(b) >= 2 and struct.unpack_from("<H", b, 0)[0] == 0x6a: return "rejected 0x6a"
        return "other %r" % b[:8]
    except socket.timeout:
        return "timeout"

try:
    srv("stop")
    open(BATTLE, "w").write(battle0 + "socket_async_recv: %d\n" % MODE)
    srv("start"); time.sleep(6)
    if sql("SELECT COUNT(*) FROM login WHERE userid='%s'" % U) == "0":
        try: rostub.Session(U + "_M", PW, log=lambda *a: None).login()
        except Exception: pass
        time.sleep(1)
    if sql("SELECT COUNT(*) FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U) == "0":
        s = enter_map(U, PW, N, log=lambda *a: None); s.quit_game(wait=2); time.sleep(3)

    s = to_select()
    m = socket.create_connection(("127.0.0.1", rostub.MAP_PORT), timeout=10)
    m.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    p = login_packet(s)
    m.sendall(p[:10]); time.sleep(0.3); m.sendall(p[10:])
    r = answer(m)
    check("1 a map login in two pieces (10 + 16 bytes, 300 ms apart) enters the map", r == "entered", r)
    m.close(); time.sleep(4)

    s = to_select()
    m = socket.create_connection(("127.0.0.1", rostub.MAP_PORT), timeout=10)
    m.sendall(login_packet(s))
    r = answer(m)
    check("2 a whole map login enters at once", r == "entered", r)
    m.close(); time.sleep(4)

    m = socket.create_connection(("127.0.0.1", rostub.MAP_PORT), timeout=10)
    m.sendall(struct.pack("<H", 0x9b) + b"\x00" * 6)
    r = answer(m, 5)
    check("3 a login start that never completes does not enter", r != "entered", r)
    m.close()
finally:
    srv("stop")
    open(BATTLE, "w").write(battle0)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
