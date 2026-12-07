#!/usr/bin/env python3
"""questlog_e2e.py <PacketTable.cpp>: Eden "Condor Hunting" (11115) taken again after its daily cooldown 11125
(S. 07.12: "квест на кондоров повторно взял, а в журнале он не обновился - висит как выполненный").
Test NPC testnpc/condortest.txt (whisper "take" = setquest 11115, "spike" = erasequest + setquest 11125), add it to the run dir map conf.
Fixed-length quest packets 0x2b3/0x2b4 had length 0 in the server table: never sent. Checks they reach BornRok."""
import os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, chat, load_lengths
L = load_lengths(sys.argv[1])
def sql(q): return subprocess.run(["mysql", "-N", "-B", "ragnarok", "-e", q], stdout=subprocess.PIPE, text=True).stdout.strip()
def qpk(pid, p):
    if pid == 0x2b1:
        n = struct.unpack_from("<I", p, 4)[0]
        return "2b1 states " + str([struct.unpack_from("<IB", p, 8 + 5 * i) for i in range(n) if struct.unpack_from("<I", p, 8 + 5 * i)[0] in (11115, 11125)])
    if pid == 0x2b2:
        n = struct.unpack_from("<I", p, 4)[0]; out = []
        off = 8
        for i in range(n):
            qid, t0, t1, num = struct.unpack_from("<IIIH", p, off)
            objs = [struct.unpack_from("<IH", p, off + 14 + 30 * j) for j in range(num)]
            if qid in (11115, 11125): out.append((qid, num, objs))
            off += 14 + 30 * 3
        return "2b2 missions " + str(out)
    if pid == 0x2b3:
        qid, state, t0, t1, num = struct.unpack_from("<IBIIH", p, 2)
        objs = [struct.unpack_from("<IH", p, 17 + 30 * j) for j in range(num)]
        return "2b3 add q=%d state=%d num=%d objs=%s" % (qid, state, num, objs)
    if pid == 0x2b4: return "2b4 del q=%d" % struct.unpack_from("<I", p, 2)
    if pid == 0x2b5: return "2b5 hunt " + p.hex()
    if pid == 0x2b7: return "2b7 active q=%d %d" % struct.unpack_from("<IB", p, 2)
    if pid in (0x8e, 0x17f):
        t = p[4:].split(b"\0")[0].decode("latin-1")
        if "condor" in t: return "msg " + t
    return None
def enter():
    s = rostub.Session("e2etesta", "e2epass1", log=lambda *a: None)
    for k in range(15):
        try: s.login(); break
        except RuntimeError: time.sleep(1)
    _, (k, c) = s.char_enter(); s.select_char(c[0][0]); s.map_enter(pad13=b"BRK\x01")
    st = Stream(s.map_sock, L); s.map_sock.sendall(struct.pack('<H', 0x7D))
    return s, st
seen = []
def show(st, sec, tag):
    for pid, p in st.packets(sec):
        if pid == 0x91: st.s.sendall(struct.pack('<H', 0x7D))
        r = qpk(pid, p)
        if os.environ.get("ALLPK") and not r: print("  [%s] pid %#x len %d" % (tag, pid, len(p)))
        if r: print("  [%s] %s" % (tag, r), flush=True); seen.append(r)
def wh(s, st, t, tag):
    m = t.encode() + b"\0"
    s.map_sock.sendall(struct.pack("<HH", 0x96, 28 + len(m)) + rostub._fixed("npc:CondorTest", 24) + m)
    show(st, 1.2, tag)
sql("DELETE FROM quest WHERE char_id=150003 AND quest_id IN (11115,11125)")
s, st = enter(); show(st, 2, "login")
wh(s, st, "take", "take")
ok1 = any(r.startswith("2b3 add q=11115 state=1 num=1 objs=[(1009, 0)]") for r in seen)
seen.clear()
wh(s, st, "spike", "spike reward")
ok2 = "2b4 del q=11115" in seen and any(r.startswith("2b3 add q=11125") for r in seen)
seen.clear()
wh(s, st, "take", "take again")
ok3 = any(r.startswith("2b3 add q=11115 state=1") for r in seen)
s.quit_game(wait=1)
print("take -> 0x2b3:", ok1, "| reward -> 0x2b4 + 0x2b3 cooldown:", ok2, "| take again -> 0x2b3:", ok3)
print("ALL OK" if ok1 and ok2 and ok3 else "SOME FAILED")
