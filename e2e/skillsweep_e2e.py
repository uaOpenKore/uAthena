#!/usr/bin/env python3
"""skillsweep_e2e.py <run-dir> <PacketTable.cpp> <out.tsv> [job,job,...]: every active skill of every class, cast
the way uOK210 casts it (S. 07.12: "проверь все скиллы - образец юОК210"). uOK210 (Task/UseSkill.pm) goes by
the inf of the 0x10f skill list: inf 4 -> on itself, inf 2 -> on the target's cell (0x113 ground form), anything
else -> on the target (here: a Hugeling for attack skills, itself for support-only ones); every 0x147 is
answered with a self cast (Receive item_skill).
Run with gm_skill_unconditional (no item / weapon / sphere requirements: only the flow is tested) and
prevent_logout 0; a fresh session per skill (menus, hiding, trick dead... would block the next one).
Outcome per skill: ok (a skill packet with its id / a unit / a menu), fail:<cause> (0x110), autorun-loop (0x147),
silent (nothing)."""
import os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub
from elemark_e2e import Stream, load_lengths
RUN, L, OUT = sys.argv[1], load_lengths(sys.argv[2]), sys.argv[3]
JOBS = [int(x) for x in sys.argv[4].split(",")] if len(sys.argv) > 4 else \
    [4008, 4009, 4010, 4011, 4012, 4013, 4015, 4016, 4017, 4018, 4019, 4020, 4021, 4046, 4047, 4049, 23, 24, 25]
MOB = 1284
MENUS = {0x11c: "warp menu", 0x177: "identify list", 0x18d: "produce list", 0x1cd: "autospell list",
         0x1ad: "arrow list", 0x12d: "vending open", 0x1a6: "egg list", 0x154: "guild?", 0x17b: "card list",
         0x1bc: "?", 0x223: "?", 0x1fc: "repair list", 0x232: "?", 0x18f: "refine?", 0x221: "upgrade list",
         0x25a: "cooking list", 0x1d1: "?", 0x0b4: "dialog", 0x7e: "?"}
UNIT = (0x11f, 0x1c9, 0x8a)

def unpack_pos(b):
    return (b[0] << 2) | (b[1] >> 6), ((b[1] & 0x3f) << 4) | (b[2] >> 4)

USER = os.environ.get("SWEEP_USER", "e2etesta")
CHAR = {"e2etesta": "E2eTesterA", "e2etestv": "E2eTesterV"}[USER]
def chat(sock, text):
    msg = ("%s : %s" % (CHAR, text)).encode("latin-1") + b"\0"
    sock.sendall(struct.pack("<HH", 0xF3, 4 + len(msg)) + msg)
def enter():
    s = rostub.Session(USER, "e2epass1", log=lambda *a: None)
    for k in range(20):
        try: s.login(); break
        except RuntimeError:
            if k == 19: raise
            time.sleep(1)
    for k in range(10):
        _, r = s.char_enter()
        if r[0] == "list": break
        time.sleep(1)
    s.select_char(r[1][0][0]); s.map_enter()
    st = Stream(s.map_sock, L); s.map_sock.sendall(struct.pack('<H', 0x7D))
    return s, st

def quit(s):
    try: s.quit_game(wait=0.3)
    except Exception: pass

def skill_list(pkts):
    out = []
    for pid, p in pkts:
        if pid == 0x10f:
            out = []
            for off in range(4, len(p) - 36, 37):
                sid, inf, lv, sp, rng = struct.unpack_from("<HIHHH", p, off)
                name = p[off + 12:off + 36].split(b"\0")[0].decode("latin-1")
                out.append((sid, inf, lv, sp, rng, name))
    return out

def cast_target(sock, sid, lv, target):
    sock.sendall(struct.pack("<H", 0x72) + b"\0" * 4 + struct.pack("<H", lv) + b"\0" * 2
                 + struct.pack("<H", sid) + b"\0" * 9 + struct.pack("<I", target))

def cast_ground(sock, sid, lv, x, y):
    sock.sendall(struct.pack("<BB3xH2xHxH6xH", 0x13, 0x01, lv, sid, x, y))

def test_once(job, sid, inf, lv, name):
    if True:
            s, st = enter()
            me, myxy, mob, mobxy = s.aid, None, None, None
            for pid, p in st.packets(1.2):
                if pid == 0x73: myxy = unpack_pos(p[6:9])
            chat(s.map_sock, "@heal"); chat(s.map_sock, "@monster %d 1" % MOB)
            for pid, p in st.packets(2.5):
                if pid in (0x7c, 0x22b, 0x22a) and mob is None:
                    cls = struct.unpack_from("<H", p, 20 if pid == 0x7c else 16)[0] if pid == 0x7c else None
                    if pid == 0x7c and cls == MOB:
                        mob, mobxy = struct.unpack_from("<I", p, 2)[0], unpack_pos(p[36:39])
                if pid == 0x7c and mob is None and struct.unpack_from("<H", p, 20)[0] == MOB:
                    mob, mobxy = struct.unpack_from("<I", p, 2)[0], unpack_pos(p[36:39])
            if mob is not None and myxy is not None and max(abs(mobxy[0] - myxy[0]), abs(mobxy[1] - myxy[1])) > 1:
                # walk next to it first, as uOK210 does for a skill out of range
                tx, ty = mobxy[0] - 1 if mobxy[0] > myxy[0] else mobxy[0] + 1, mobxy[1]
                s.map_sock.sendall(bytes([0xA7, 0, 0, 0, 0, tx >> 2, ((tx & 3) << 6) | (ty >> 4), (ty & 0xF) << 4]))
                for pid, p in st.packets(0.25 * max(abs(tx - myxy[0]), abs(ty - myxy[1])) + 0.6):
                    if pid == 0x7b and struct.unpack_from("<I", p, 2)[0] == mob:
                        pass
            if mob is None:
                quit(s); return "-", "nomob", ""
            if inf & 2:
                how = "ground@mob"; cast_ground(s.map_sock, sid, lv, *mobxy)
            elif inf == 4:
                how = "self"; cast_target(s.map_sock, sid, lv, me)
            elif inf & 1:
                how = "mob"; cast_target(s.map_sock, sid, lv, mob)
            else:
                how = "self(support)"; cast_target(s.map_sock, sid, lv, me)
            seen, outcome, detail, autoruns = [], None, "", 0
            deadline = time.time() + 3.0
            while time.time() < deadline and outcome is None:
                for pid, p in st.packets(0.3):
                    seen.append(pid)
                    if pid in (0x1de, 0x114, 0x11a, 0x117) and struct.unpack_from("<H", p, 2)[0] == sid:
                        outcome = "ok"; detail = "0x%x" % pid
                    elif pid == 0x13e and struct.unpack_from("<H", p, 14)[0] == sid:
                        ct = struct.unpack_from("<I", p, 20)[0]
                        deadline = max(deadline, time.time() + ct / 1000.0 + 2.0)
                    elif pid in UNIT:
                        if pid != 0x8a: outcome = "ok"; detail = "unit 0x%x" % pid
                    elif pid in MENUS and pid not in (0x7e,):
                        outcome = "ok"; detail = "menu 0x%x %s" % (pid, MENUS[pid])
                    elif pid == 0x110 and os.environ.get("ONLY"):
                        detail += " 110:" + p.hex()
                        if struct.unpack_from("<H", p, 2)[0] == sid: outcome = "fail:%d/%d" % (p[8], p[9])
                    elif pid == 0x110 and struct.unpack_from("<H", p, 2)[0] == sid:
                        outcome = "fail:%d/%d" % (p[8], p[9]); detail = p.hex()
                    elif pid == 0x147:
                        autoruns += 1
                        a_sid = struct.unpack_from("<H", p, 2)[0]
                        if autoruns > 3:
                            outcome = "autorun-loop"; detail = "0x147 x%d" % autoruns
                        else:
                            cast_target(s.map_sock, a_sid, lv, me)  # what uOK210 does
                    elif pid == 0x91 or pid == 0x92:
                        outcome = "ok"; detail = "map change 0x%x" % pid
                    elif pid == 0x88 and struct.unpack_from("<I", p, 2)[0] == me:
                        outcome = outcome or "ok"; detail = detail or "moved 0x88"
                    elif pid == 0x196 and struct.unpack_from("<I", p, 4)[0] in (me, mob) and p[8] == 1:
                        outcome = outcome or "ok"; detail = detail or "status 0x196 type %d" % struct.unpack_from("<H", p, 2)[0]
                    if outcome: break
            if outcome is None:
                pre = detail
                outcome = "autorun-%d" % autoruns if autoruns else "silent"
                uniq = []
                for x in seen:
                    if x not in uniq: uniq.append(x)
                detail = pre + " | " + " ".join("%x" % x for x in uniq[:25])
            chat(s.map_sock, "@killmonster2"); st.drain(0.3)
            quit(s)
            return how, outcome, detail


done = set()
if os.path.exists(OUT):
    for l in open(OUT):
        f = l.split("\t")
        if len(f) > 2 and f[0] != "job": done.add(int(f[1]))
out = open(OUT, "a")
if os.path.getsize(OUT) == 0:
    out.write("job\tskill\tname\tinf\tlv\thow\toutcome\tdetail\n"); out.flush()

for job in JOBS:
    s, st = enter(); st.drain(1.5)
    pk = []
    for cmd in ("@job %d" % job, "@lvup 99", "@joblvup 70", "@allskill", "@str 99", "@agi 99", "@vit 99", "@int 99", "@dex 99", "@luk 99"):
        chat(s.map_sock, cmd); pk += list(st.packets(0.6))
    pk += list(st.packets(1.0))
    only = [int(x) for x in os.environ.get("ONLY", "").split(",") if x]
    skills = [x for x in skill_list(pk) if x[1] and x[2] > 0 and (x[0] in only if only else x[0] not in done)]
    quit(s)
    print("job %d: %d skills to test" % (job, len(skills)), flush=True)
    for sid, inf, lv, sp, rng, name in skills:
        done.add(sid)
        for attempt in range(3):
            how, outcome, detail = test_once(job, sid, inf, lv, name)
            if outcome != "silent" or how not in ("mob", "ground@mob"):
                break
            detail = "try%d %s" % (attempt + 1, detail)
        out.write("%d\t%d\t%s\t%d\t%d\t%s\t%s\t%s\n" % (job, sid, name, inf, lv, how, outcome, detail)); out.flush()
        print("  %4d %-24s inf %2d %-14s %s %s" % (sid, name, inf, how, outcome, detail[:60]), flush=True)
print("DONE", flush=True)
