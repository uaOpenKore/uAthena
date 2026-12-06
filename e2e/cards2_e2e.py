#!/usr/bin/env python3
"""e2e of the card bonuses added 2026-12-06: bSkillUseSP, bonus2 with a skill NAME (bSkillAtk),
bAddEffMagic, bBreakEleImmune, bAddRace2DropItem. Needs test armors 29992-29995 in the run dir db
(see the run's item_db2.txt). Usage: cards2_e2e.py <PacketTable.cpp>"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub  # noqa: E402
from elemark_e2e import Stream, Fight, MobDied, chat, load_lengths, use_skill, FIRE_BOLT  # noqa: E402

SP_SP = 7
res = []


def check(name, ok, info=""):
    res.append(ok)
    print("%s  %s  %s" % ("ok  " if ok else "FAIL", name, info))


def main():
    L = load_lengths(sys.argv[1])
    s = rostub.Session("e2etesta", "e2epass1")
    s.login()
    _, (k, c) = s.char_enter()
    s.select_char(c[0][0])
    assert s.map_enter()[0] == "ok"
    sock = s.map_sock
    st = Stream(sock, L)
    st.drain(3)
    for cmd in ("@alive", "@killmonster2", "@job 2", "@lvup 80", "@allskill", "@int -300", "@int 20", "@dex -300", "@dex 160", "@heal"):
        chat(sock, cmd)
        st.drain(0.8)

    items = {}
    for nid in (29992, 29993, 29994, 29995):
        chat(sock, "@item %d 1" % nid)
        for pid, p in st.packets(2):
            if pid in (0xA0, 0x2D4) and struct.unpack_from("<H", p, 6)[0] == nid:
                items[nid] = struct.unpack_from("<H", p, 2)[0]
    assert len(items) == 4, items

    def equip(nid):
        sock.sendall(struct.pack("<HHH", 0xA9, items[nid], 16))
        st.drain(1.2)

    def unequip(nid):
        sock.sendall(struct.pack("<HH", 0xAB, items[nid]))
        st.drain(1.2)

    class F(Fight):
        def spawn_class(self, cls):
            chat(self.sock, "@monster %d 1" % cls)
            for pid, p in self.st.packets(6):
                if pid == 0x7C:  # the class may be a look-alike for clients without that sprite
                    self.mob = struct.unpack_from("<I", p, 2)[0]
                    self.mob_dead = False
                    self.st.drain(0.5)
                    return
            raise RuntimeError("no spawn %d" % cls)

    f = F(st, sock)

    # ---- A: bSkillUseSP + bSkillAtk by skill name
    def fb_series(n):
        dm, spd = [], []
        for _ in range(n):
            chat(sock, "@heal")
            st.drain(0.6)
            if f.mob_dead or f.mob is None:
                f.spawn_class(1284)
            use_skill(sock, FIRE_BOLT, f.mob)
            sp, dmg = [], None
            for pid, p in st.packets(2.5):
                if pid == 0xB0 and struct.unpack_from("<H", p, 2)[0] == SP_SP:
                    sp.append(struct.unpack_from("<I", p, 4)[0])
                elif pid == 0x1DE and struct.unpack_from("<H", p, 2)[0] == FIRE_BOLT:
                    dmg = struct.unpack_from("<i", p, 24)[0]
                elif pid == 0x80 and struct.unpack_from("<I", p, 2)[0] == f.mob and p[6] == 1:
                    f.mob_dead = True
            if dmg is None:
                continue
            dm.append(dmg)
            spd.append(sp)
        return dm, spd

    f.spawn_class(1284)
    d0, sp0 = fb_series(5)
    equip(29992)
    d1, sp1 = fb_series(5)
    unequip(29992)
    print("FB plain dmg %s sp-updates %s" % (d0, sp0[:2]))
    print("FB +SkillUseSP/SkillAtk dmg %s sp-updates %s" % (d1, sp1[:2]))
    r = (sum(d1) / len(d1)) / (sum(d0) / len(d0))
    check("bonus2 bSkillAtk,\"MG_FIREBOLT\",100 (skill name) doubles Fire Bolt", 1.8 <= r <= 2.2, "ratio %.3f" % r)
    # after @heal SP is full; a cast that costs SP sends a lower SP value, a free cast sends none / the same
    paid0 = all(len(v) > 0 for v in sp0)   # every plain cast sends a lower SP value
    free1 = all(len(v) == 0 for v in sp1)   # a free cast sends no SP update at all
    check("bSkillUseSP 100 makes Fire Bolt free", free1 and paid0 > 0, "plain %s / bonus %s" % (sp0, sp1))

    # ---- B: bAddEffMagic Stun 100%
    equip(29993)
    if f.mob_dead:
        f.spawn_class(1284)
    chat(sock, "@heal")
    st.drain(0.5)
    use_skill(sock, FIRE_BOLT, f.mob)
    stunned = False
    for pid, p in st.packets(3):
        if pid in (0x119, 0x229) and struct.unpack_from("<I", p, 2)[0] == f.mob:
            if struct.unpack_from("<H", p, 6)[0] == 3:
                stunned = True
    unequip(29993)
    check("bAddEffMagic Eff_Stun 10000: Fire Bolt stuns the target", stunned)

    # ---- C: bBreakEleImmune Fire on Jakk (Fire 2: fire does 0%)
    chat(sock, "@killmonster2")
    st.drain(1)
    chat(sock, "@int 99")
    st.drain(1)
    f.spawn_class(1130)

    def one_fb():
        chat(sock, "@heal")
        st.drain(0.5)
        for _ in range(6):
            try:
                d, _ = f.cast(FIRE_BOLT)
                return d
            except MobDied:
                f.spawn_class(1130)
                return None
            except RuntimeError:  # cast interrupted by the Jakk's hits
                st.drain(0.5)
        return None
    plain = [one_fb() for _ in range(3)]
    equip(29995)
    broke = [one_fb() for _ in range(3)]
    unequip(29995)
    print("Jakk FB plain %s  with bBreakEleImmune %s" % (plain, broke))
    check("Fire Bolt on Fire-2 Jakk: 0 without, >0 with bBreakEleImmune",
          all(d == 0 for d in plain if d is not None) and all(d and d > 20 for d in broke if d is not None))

    # ---- D: bAddRace2DropItem 603 from Scaraba only
    chat(sock, "@killmonster2")
    st.drain(1)
    equip(29994)

    def kill_and_drops(cls):
        f.spawn_class(cls)
        got = []
        for _ in range(4):
            chat(sock, "@heal")
            st.drain(0.4)
            use_skill(sock, FIRE_BOLT, f.mob)
            dead = False
            for pid, p in st.packets(3):
                if pid == 0x9E:
                    got.append(struct.unpack_from("<H", p, 6)[0])
                elif pid == 0x1DE:
                    print("    hit", struct.unpack_from("<i", p, 24)[0])
                elif pid == 0x110:
                    print("    fail", p.hex())
                elif pid == 0x80 and struct.unpack_from("<I", p, 2)[0] == f.mob and p[6] == 1:
                    dead = True
            if dead:
                for pid, p in st.packets(2):
                    if pid == 0x9E:
                        got.append(struct.unpack_from("<H", p, 6)[0])
                return True, got
        return False, got
    dead_s, drops_s = kill_and_drops(2083)
    dead_h, drops_h = kill_and_drops(1284)
    unequip(29994)
    print("Scaraba killed=%s drops=%s ; Hugeling killed=%s drops=%s" % (dead_s, drops_s, dead_h, drops_h))
    check("Old Blue Box drops from a Scaraba", dead_s and 603 in drops_s)
    check("no Old Blue Box from a non-Scaraba", dead_h and 603 not in drops_h)

    chat(sock, "@killmonster2")
    st.drain(1)
    s.quit_game()
    print("ALL OK" if all(res) else "SOME FAILED")


if __name__ == "__main__":
    main()
