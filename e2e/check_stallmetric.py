#!/usr/bin/env python3
"""Checks the map-server log of a run_metrics.sh run for the stall-cause metrics (S. 2026-12-11: a 236 ms main-loop
spike on prod and no way to tell what caused it).

metrics_e2e.py sends a GM @reloadscript as a chat packet (0x00f3) of E2eTesterA: one packet that keeps the main loop
busy for seconds. Expected in map.out:
  1. a slow_packet line naming that packet, the character and the time it took (no IP address);
  2. the slow_loop line of that round with the thread's CPU time, the time it was off the CPU and the rx_drain time;
  3. the minute LOOPMETRIC line with the VM steal time.
Usage: python3 -I check_stallmetric.py <run-dir>/map.out"""
import re, sys

log = open(sys.argv[1], encoding="utf-8", errors="replace").read()
fail = 0

def check(name, ok, detail=""):
    global fail
    print(("ok   " if ok else "FAIL ") + name + (("  " + detail) if detail else ""))
    if not ok:
        fail += 1

pk = re.findall(r"\[LOOPMETRIC\] slow_packet at=\d\d:\d\d:\d\d cmd=0x([0-9a-f]{4}) ms=(\d+) cpu_ms=(\d+) "
                r"aid=(\d+) cid=(\d+) name='([^']*)' map=(\S+)", log)
chat = [p for p in pk if p[0] == "00f3" and p[5] == "E2eTesterA"]
check("slow_packet names the chat packet of E2eTesterA", bool(chat), str(pk[:3]))
if chat:
    check("slow_packet: the @reloadscript took over 100 ms", int(chat[0][1]) > 100, chat[0][1])
    check("slow_packet: aid/cid of E2eTesterA", chat[0][3] == "2000006" and chat[0][4] == "150003", str(chat[0][3:5]))
sp = [l for l in log.splitlines() if "slow_packet" in l]
check("slow_packet lines carry no IP address", not any(re.search(r"\b\d{1,3}(\.\d{1,3}){3}\b", l) for l in sp))

sl = re.findall(r"\[LOOPMETRIC\] slow_loop at=\S+ ms=(\d+) phase=(\S+) timers=\d+ send/recv=\d+ parse=\d+ "
                r"drain=(\d+) cpu_ms=(\d+) offcpu_ms=(\d+) nivcsw=(\d+) majflt=(\d+) top=", log)
check("slow_loop has drain/cpu_ms/offcpu_ms/nivcsw/majflt", bool(sl), str(sl[:2]))
if sl:
    big = max(sl, key=lambda r: int(r[0]))
    check("slow_loop: the @reloadscript round was mostly CPU work (cpu_ms >= ms/2)",
          int(big[3]) * 2 >= int(big[0]), str(big))
    check("slow_loop: offcpu_ms = ms - cpu_ms (or 0)", int(big[4]) == max(0, int(big[0]) - int(big[3])), str(big))

mn = re.findall(r"\[LOOPMETRIC\] map-server_sql up=\S+ .* steal_ms=(\d+) ", log)
check("minute line has steal_ms", bool(mn))

print("ALL PASSED" if fail == 0 else "%d FAILED" % fail)
sys.exit(1 if fail else 0)
