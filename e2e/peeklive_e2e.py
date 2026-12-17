#!/usr/bin/env python3
"""peeklive_e2e.py <run dir>: what stands beyond a portal, live (option B, S. 2026-12-17 «в риалтайме видеть объекты
на соседе»). Portal prontera 107,215 -> prt_in 240,139 (one map-server). Watcher W (BornRok build 556) stands next to
it on prontera; walker K stands by the exit on prt_in; old watcher O (BornRok build 555) stands there too.
 1 W gets the 0x7b01 snapshot of prt_in with K in it
 2 K walks: W gets 0x7b02 type 0 for K with K's goal, without waiting for a snapshot
 3 K stops / logs out: W gets 0x7b02 type 2 for K
 4 O (build 555) gets snapshots but no 0x7b02 (an older client would not frame it)
 5 the watched spot is awake (S. 17.12 «соседняя лока должна оживать, а не уходить в сон»): a GM spawns 5 Porings
   by the prt_fild08 exit of the prontera 156,22 portal and leaves (nobody on prt_fild08); F stands by the portal on
   prontera: the Porings there walk (0x7b02 type 0)"""
import os, struct, subprocess, sys, time
SCR = "/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad"
sys.path.insert(0, SCR + "/e2e/tools")
import rostub  # noqa: E402
from elemark_e2e import Stream, load_lengths  # noqa: E402
SP = SCR + "/e2e/tools"
run = sys.argv[1]
MYSQL = ["mysql", "--no-defaults", "-h127.0.0.1", "-uragnarok", "-pragnarok", "ragnarok", "-N", "-B", "-e"]
def sql(q): return subprocess.run(MYSQL + [q], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
def srv(a): subprocess.run(["bash", os.path.join(SP, "srv.sh"), a, run], stdout=subprocess.DEVNULL)
ok = True
def check(n, c, d=""):
    global ok
    print("%s  %s%s" % ("ok  " if c else "FAIL", n, ("  [%s]" % (d,)) if d and not c else ""), flush=True); ok = ok and c
L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
PW = "plpw1"
USERS = {"plwat": ("PlWatch", "prontera", 107, 219), "plwlk": ("PlWalk", "prt_in", 238, 136),
         "plold": ("PlOld", "prontera", 108, 219), "plfld": ("PlField", "prontera", 156, 26),
         "plgm": ("PlGm", "prt_fild08", 170, 368)}
def clean():
    for u in USERS:
        sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % u)
        sql("DELETE FROM login WHERE userid='%s'" % u)

class Client:
    def __init__(self, user, build):
        end = time.time() + 30
        while True:
            try:
                s = rostub.Session(user, PW, log=lambda *a: None)
                s.login(); s.char_enter(); s.select_char(0)
                if self.enter(s, build): break
            except Exception:
                pass
            if time.time() > end: raise RuntimeError("cannot log in " + user)
            time.sleep(1)
        self.s = s; self.st = Stream(s.map_sock, L); self.pk = []
    @staticmethod
    def enter(s, build):
        # rostub.map_enter with the BornRok marker (BRK, bytes 13-15) and its build in bytes 2-3
        import socket
        k = socket.create_connection((rostub.HOST, rostub.MAP_PORT), timeout=15)
        s.map_sock = k
        pkt = (struct.pack("<H", 0x9b) + struct.pack("<H", build) + struct.pack("<I", s.aid) + b"\x65"
               + struct.pack("<I", s.cid) + b"BRK\x00" + struct.pack("<I", s.lid1)
               + struct.pack("<I", int(time.time() * 1000) & 0xFFFFFFFF) + bytes([s.sex or 0]))
        k.sendall(pkt)
        dl = time.time() + 15
        rostub._recv_exact(k, 4, dl)
        cmd = struct.unpack("<H", rostub._recv_exact(k, 2, dl))[0]
        if cmd != 0x73: return False
        b = rostub._recv_exact(k, 9, dl); k.sendall(struct.pack("<H", 0x7d))
        if os.environ.get("PLDEBUG"):
            x = (b[4] << 2) | (b[5] >> 6); y = ((b[5] & 0x3f) << 4) | (b[6] >> 4); print("enter", s.aid, x, y)
        return True
    def pump(self, sec):
        try:
            for pid, p in self.st.packets(sec): self.pk.append((pid, p))
        except (ConnectionError, OSError):
            pass
    def walk(self, x, y):
        self.s.map_sock.sendall(struct.pack("<HBBB", 0xA7, 0, 0, 0x44) + bytes([(x >> 2) & 0xFF, ((x << 6) | ((y >> 4) & 0x3F)) & 0xFF, (y << 4) & 0xFF]))
    def quit(self):
        try: self.s.quit_game(wait=2)
        except Exception: pass

def snap_gids(pk, mapname):
    out = set()
    for pid, p in pk:
        if pid != 0x7b01 or p[4:20].split(b"\0")[0].decode() != mapname: continue
        n = struct.unpack_from("<H", p, 20)[0]; o = 22
        for _ in range(n):
            out.add(struct.unpack_from("<I", p, o)[0]); o += 40 + p[o + 19]
    return out
def lives(pk, gid):
    return [struct.unpack_from("<BBIHHHHHI", p, 2) for pid, p in pk if pid == 0x7b02 and struct.unpack_from("<I", p, 4)[0] == gid]

try:
    srv("stop"); clean()
    aids = {}
    for u, (name, m, x, y) in USERS.items():
        sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s', '%s', 'M', 'a@a.com', %d)" % (u, PW, 99 if u == "plgm" else 0))
        aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % u)); aids[u] = aid
        sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
            "VALUES (%d,0,'%s',0,10,10,200,200,20,20,'%s',%d,%d,'prontera',150,150)" % (aid, name, m, x, y))
    srv("start"); time.sleep(8)
    k = Client("plwlk", 556); k.pump(2)
    w = Client("plwat", 556); o = Client("plold", 555)
    w.pump(2); o.pump(0.5)
    if os.environ.get("PLDEBUG"):
        for pid, p in k.pk:
            if pid == 0x7b01:
                n = struct.unpack_from("<H", p, 20)[0]; o_ = 22
                for _ in range(n):
                    g, c, x, y = struct.unpack_from("<IHHH", p, o_); print("K sees", p[4:20].split(b"\0")[0], g, c, x, y); o_ += 40 + p[o_ + 19]
                break
        print("W pids", sorted(set(hex(pid) for pid, _ in w.pk)), "K", sorted(set(hex(pid) for pid, _ in k.pk)))
    kid = aids["plwlk"]
    check("1 W gets the snapshot of prt_in with K in it", kid in snap_gids(w.pk, "prt_in"), sorted(snap_gids(w.pk, "prt_in"))[:10])
    w.pk.clear(); o.pk.clear()
    k.walk(240, 139); t0 = time.time()
    w.pump(0.4); o.pump(0.1)
    k.pump(0.3)
    if os.environ.get("PLDEBUG"): print("K after walk", [(hex(pid), p.hex()) for pid, p in k.pk if pid in (0x87, 0x88, 0x86)])
    walks = [e for e in lives(w.pk, kid) if e[0] == 0]
    check("2 K walks: W gets 0x7b02 type 0 with its goal (240,139) within 0.4 s", any(e[5:7] == (240, 139) for e in walks), (walks, lives(w.pk, kid)))
    w.pump(2.5); o.pump(0.5)
    k.quit(); w.pump(1.5); o.pump(0.5)
    gone = [e for e in lives(w.pk, kid) if e[0] == 2]
    check("3 K logs out: W gets 0x7b02 type 2", bool(gone), lives(w.pk, kid))
    check("4 O (build 555) gets snapshots but no 0x7b02",
          any(pid == 0x7b01 for pid, _ in o.pk) and not any(pid == 0x7b02 for pid, _ in o.pk),
          sorted(set(hex(pid) for pid, _ in o.pk)))
    w.quit(); o.quit()
    g = Client("plgm", 0x3339); g.pump(2)
    msg = b"PlGm : @monster poring 5\0"; g.s.map_sock.sendall(struct.pack("<HH", 0xf3, 4 + len(msg)) + msg); g.pump(2)
    g.quit(); time.sleep(4)
    f = Client("plfld", 556)
    end = time.time() + 30  # until the GM has left prt_fild08 (its logout takes a few seconds)
    while time.time() < end:
        f.pk.clear(); f.pump(1)
        if snap_gids(f.pk, "prt_fild08") and aids["plgm"] not in snap_gids(f.pk, "prt_fild08"): break
    f.pk.clear(); f.pump(10)
    if os.environ.get("PLDEBUG"):
        seen = []
        for pid, p in f.pk:
            if pid == 0x7b01:
                n = struct.unpack_from("<H", p, 20)[0]; o_ = 22; row = []
                for _ in range(n):
                    g, c, x, y, tx, ty = struct.unpack_from("<IHHHHH", p, o_); row.append((g % 100000, c, x, y, tx, ty)); o_ += 40 + p[o_ + 19]
                seen.append((p[4:20].split(b"\0")[0], row))
        for r in seen[:3] + seen[-2:]: print("F snap", r)
    pcs = set(aids.values())
    mobwalks = [p for pid, p in f.pk if pid == 0x7b02 and p[2] == 0 and struct.unpack_from("<I", p, 4)[0] not in pcs]
    check("5 the mobs by the far side of an empty map's portal walk (0x7b02 type 0)", len(mobwalks) >= 2,
          (len(mobwalks), len(snap_gids(f.pk, "prt_fild08"))))
    f.quit()
finally:
    srv("stop"); clean()
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
