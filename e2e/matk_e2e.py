#!/usr/bin/env python3
"""e2e check of bonus bMatk / bonus2 bMagicAtkEle.

The run dir's db/item_db2.txt must hold two test armors:
  29990 { bonus bMatk,100; }                 29991 { bonus2 bMagicAtkEle,Ele_Fire,100; }
A GM Mage reads its MATK (0xb0 SP_MATK1/SP_MATK2) bare, with 29990 equipped (expect +100) and after
unequip (back), then casts Fire Bolt / Lightning Bolt lv1 on a Hugeling without and with 29991:
Fire Bolt must double, Lightning Bolt must not move.
Usage: python3 -I matk_e2e.py <BornRok src/net/PacketTable.cpp> [rounds]
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rostub  # noqa: E402
from elemark_e2e import Stream, Fight, MobDied, chat, load_lengths, FIRE_BOLT, LIGHTNING_BOLT  # noqa: E402

SP_MATK1, SP_MATK2 = 43, 44


def matk_after(st, sock, action, seconds=2.0):
    """Run action(), return the last (matk1, matk2) seen in 0xb0 updates (None if not sent)."""
    action()
    m = {}
    for pid, p in st.packets(seconds):
        if pid == 0xB0:
            typ, val = struct.unpack_from("<HI", p, 2)
            if typ in (SP_MATK1, SP_MATK2):
                m[typ] = val
    return m.get(SP_MATK1), m.get(SP_MATK2)


def get_item(st, sock, nameid):
    chat(sock, "@item %d 1" % nameid)
    for pid, p in st.packets(3):
        if pid in (0xA0, 0x2D4) and struct.unpack_from("<H", p, 6)[0] == nameid:
            return struct.unpack_from("<H", p, 2)[0]
    raise RuntimeError("no item %d" % nameid)


def main():
    lengths = load_lengths(sys.argv[1])
    rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 6
    s = rostub.Session("e2etesta", "e2epass1")
    s.login()
    _, (kind, chars) = s.char_enter()
    s.select_char(chars[0][0])
    assert s.map_enter()[0] == "ok"
    sock = s.map_sock
    st = Stream(sock, lengths)
    st.drain(3)
    for cmd in ("@job 2", "@lvup 80", "@allskill", "@int -300", "@int 20", "@dex -300", "@dex 160", "@heal"):
        chat(sock, cmd)
        st.drain(0.8)

    results = []

    def check(name, ok, info=""):
        results.append(ok)
        print("%s  %s  %s" % ("ok  " if ok else "FAIL", name, info))

    # ---- bMatk
    chat(sock, "@int -1"); st.drain(1)
    base = matk_after(st, sock, lambda: chat(sock, "@int 1"))
    i1 = get_item(st, sock, 29990)
    on = matk_after(st, sock, lambda: sock.sendall(struct.pack("<HHH", 0xA9, i1, 16)))
    off = matk_after(st, sock, lambda: sock.sendall(struct.pack("<HH", 0xAB, i1)))
    print("MATK bare=%s  with bMatk 100=%s  unequipped=%s" % (base, on, off))
    check("bMatk +100 on both MATK values", on[0] == base[0] + 100 and on[1] == base[1] + 100)
    check("unequip restores MATK", off == base)

    # ---- bMagicAtkEle
    f = Fight(st, sock)
    f.spawn()

    def series(n):
        fb, lb = [], []
        while len(fb) < n:
            chat(sock, "@heal")
            st.drain(0.4)
            if f.mob_dead:
                f.spawn()
            try:
                d1, _ = f.cast(FIRE_BOLT)
                d2, _ = f.cast(LIGHTNING_BOLT)
            except MobDied:
                f.spawn()
                continue
            fb.append(d1)
            lb.append(d2)
        return fb, lb

    fb0, lb0 = series(rounds)
    i2 = get_item(st, sock, 29991)
    sock.sendall(struct.pack("<HHH", 0xA9, i2, 16))
    st.drain(1.5)
    fb1, lb1 = series(rounds)
    mean = lambda v: sum(v) / len(v)
    print("no bonus : FB %s  LB %s" % (fb0, lb0))
    print("Fire +100: FB %s  LB %s" % (fb1, lb1))
    r_fb, r_lb = mean(fb1) / mean(fb0), mean(lb1) / mean(lb0)
    check("Fire Bolt x2 with bMagicAtkEle Fire 100", 1.8 <= r_fb <= 2.2, "ratio %.3f" % r_fb)
    check("Lightning Bolt unchanged", 0.85 <= r_lb <= 1.15, "ratio %.3f" % r_lb)
    sock.sendall(struct.pack("<HH", 0xAB, i2))
    st.drain(1)
    s.quit_game()
    print("ALL OK" if all(results) else "SOME FAILED")
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    main()
