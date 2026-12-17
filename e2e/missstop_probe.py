#!/usr/bin/env python3
"""missstop_probe.py <run dir>: does the server stop a walking player on a MISS? (S. 17.12: only damaging hits should
stop the character). A GM with AGI 99 (Flee far above a Hornet's hit) walks back and forth by 4 aggressive Familiars;
every 0x8a at it and every 0x88 (fixpos) / 0x87 (walk ok) of its own are logged with the time."""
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
L = load_lengths("/root/BornRok/src/net/PacketTable.cpp")
U, PW = "msprobe", "mspw1"
def clean():
    sql("DELETE c FROM `char` c JOIN login l USING(account_id) WHERE l.userid='%s'" % U); sql("DELETE FROM login WHERE userid='%s'" % U)
try:
    srv("stop"); clean()
    sql("INSERT INTO login (userid, user_pass, sex, email, level) VALUES ('%s','%s','M','a@a.com',99)" % (U, PW))
    aid = int(sql("SELECT account_id FROM login WHERE userid='%s'" % U))
    sql("INSERT INTO `char` (account_id,char_num,name,class,base_level,job_level,agi,luk,hp,max_hp,sp,max_sp,last_map,last_x,last_y,save_map,save_x,save_y) "
        "VALUES (%d,0,'MsProbe',0,99,10,99,99,9000,9000,20,20,'prt_fild08',170,360,'prontera',150,150)" % aid)
    srv("start"); time.sleep(8)
    s = rostub.Session(U, PW, log=lambda *a: None); s.login(); s.char_enter(); s.select_char(0); s.map_enter()
    st = Stream(s.map_sock, L); t0 = time.time()
    def chat(t):
        m = ("MsProbe : " + t).encode() + b"\0"; s.map_sock.sendall(struct.pack("<HH", 0xf3, 4 + len(m)) + m)
    def walk(x, y):
        s.map_sock.sendall(struct.pack("<HBBB", 0xA7, 0, 0, 0x44) + bytes([(x >> 2) & 0xFF, ((x << 6) | ((y >> 4) & 0x3F)) & 0xFF, (y << 4) & 0xFF]))
    log = []
    def pump(sec):
        for pid, p in st.packets(sec):
            t = time.time() - t0
            if pid == 0x8a and struct.unpack_from("<I", p, 6)[0] == aid:
                log.append((round(t, 2), "hit", struct.unpack_from("<h", p, 22)[0], p[26]))
            elif pid == 0x88 and struct.unpack_from("<I", p, 2)[0] == aid:
                log.append((round(t, 2), "FIXPOS", struct.unpack_from("<HH", p, 6)))
            elif pid == 0x87:
                log.append((round(t, 2), "walkok"))
    pump(1); chat("@monster 1005 4"); pump(3)
    for i in range(6):
        walk(170 + (8 if i % 2 == 0 else -8), 360); pump(3)
    hits = [e for e in log if e[1] == "hit"]
    print("hits", len(hits), "damaging", sum(1 for e in hits if e[2] > 0), "fixpos", sum(1 for e in log if e[1] == "FIXPOS"))
    for e in log: print(e)
finally:
    srv("stop"); clean()
