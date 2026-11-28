#!/usr/bin/env python3
"""conasync_e2e.py <run dir>: a console that does not take the output no longer stops a server (S. 2026-11-28: the
map-server's loop stood 1.4 s while the disk was busy; its log is a plain write() to a file). The map-server is
started with stdout/stderr on a FIFO that nobody reads (pipe size set to 4 KB: a write() there blocks once it is
full, like a throttled disk write):
 1 the map-server still comes up and a character enters the map
 2 once the FIFO is read, every line is there in order: the startup banner, then the character's login
 3 after SIGINT the map-server stops cleanly, its last lines (the final stage) reach the FIFO too"""
import fcntl, os, signal, subprocess, sys, time, select
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/c1/e2e")
import rostub  # noqa: E402
from e2elib import enter_map  # noqa: E402
SP = os.path.dirname(os.path.abspath(__file__))
run = sys.argv[1]
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
def srv(a): subprocess.run([os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
fifo = os.path.join(run, "map.fifo")

def drain(fd, secs):
    buf = b""; end = time.time() + secs
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.5)
        if r:
            try: d = os.read(fd, 65536)
            except BlockingIOError: d = b""
            if d: buf += d; end = max(end, time.time() + 1)
    return buf.decode("latin-1")

srv("stop"); srv("start"); time.sleep(5)
mp = None
try:
    for p in subprocess.run(["pgrep", "-f", "^./map-server_sql"], stdout=subprocess.PIPE, text=True).stdout.split():
        if os.readlink("/proc/%s/cwd" % p) == run: os.kill(int(p), signal.SIGKILL)
    time.sleep(2)
    if os.path.exists(fifo): os.unlink(fifo)
    os.mkfifo(fifo)
    rfd = os.open(fifo, os.O_RDONLY | os.O_NONBLOCK)  # a reader exists, it just does not read yet
    fcntl.fcntl(rfd, 1031, 4096)  # F_SETPIPE_SZ: one page, so the startup output alone fills it
    out = open(fifo, "wb")
    mp = subprocess.Popen(["./map-server_sql"], cwd=run, stdout=out, stderr=out, stdin=subprocess.DEVNULL, start_new_session=True)
    out.close()
    entered = False; err = ""
    end = time.time() + 90
    while time.time() < end and not entered:
        try:
            s = enter_map("user8", "heavypw8", "ConAsync", log=lambda *a: None); entered = True
            try: s.quit_game(wait=1)
            except Exception: pass
        except Exception as e:
            err = repr(e)[:80]; time.sleep(3)
    check("1 with an unread FIFO as its console the map-server comes up, a character enters", entered, err)
    text = drain(rfd, 10)
    a = text.find("eAthena Development Team"); b = text.find("logged in")
    check("2 the FIFO then has every line in order: banner, then the login", 0 <= a < b, (a, b, len(text)))
    mp.send_signal(signal.SIGINT)
    rest = ""; end = time.time() + 40
    while time.time() < end:  # read while it stops: its last lines go through the same FIFO
        rest += drain(rfd, 1)
        if mp.poll() is not None:
            rest += drain(rfd, 2); break
    allout = text + rest
    check("3 SIGINT: the map-server stops, 'Successfully terminated.' reaches the FIFO",
          mp.poll() is not None and "Successfully terminated." in allout, (mp.poll(), rest[-200:]))
    os.close(rfd)
finally:
    if mp and mp.poll() is None: mp.kill()
    srv("stop")
    if os.path.exists(fifo): os.unlink(fifo)
print("ALL PASSED" if ok else "FAILED")
sys.exit(0 if ok else 1)
