#!/bin/bash
# run_stall.sh <run-dir>: GM @reloadscript (one slow chat packet) + a minute of uptime, then check_stallmetric.py
E=/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad/e2e/tools
RUN="$1"; M="mysql --no-defaults -h127.0.0.1 -uragnarok -pragnarok ragnarok"
$M -e "UPDATE login SET level=99 WHERE account_id=2000006"
bash "$E/srv.sh" stop "$RUN" > /dev/null; bash "$E/srv.sh" start "$RUN" | tail -1
t0=$(date +%s)
(cd "$E" && timeout 120 python3 -I metrics_e2e.py /root/BornRok/src/net/PacketTable.cpp)
while [ $(( $(date +%s) - t0 )) -lt 75 ]; do sleep 5; done
bash "$E/srv.sh" stop "$RUN" > /dev/null
$M -e "UPDATE login SET level=0 WHERE account_id=2000006"
grep -a 'slow_packet\|slow_loop' "$RUN/map.out" | cut -c1-260
python3 -I "$E/check_stallmetric.py" "$RUN/map.out"
# S. 2026-12-11 "пофикси все утечки": every server must stop with no leak (after a @reloadscript, too)
lk=0
for f in login char map; do
	if grep -aq "No memory leaks found" "$RUN/$f.out"; then echo "ok   $f: no memory leaks"
	else echo "FAIL $f: memory leaks"; cat "$RUN/log/$f-server_sql.leaks" 2>/dev/null; lk=1; fi
done
[ $lk = 0 ] && echo "LEAKS: NONE" || echo "LEAKS FOUND"
