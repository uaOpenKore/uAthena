#!/bin/bash
# run_leaks.sh <run-dir>: drive the code paths whose memory prod reported as leaked at shutdown (12.12), stop the
# stand, require "No memory leaks found" from login, char and map.
E=/tmp/claude-0/-root-uaroClient/f1b47459-6a36-42ec-9fb0-528e8a9c2531/scratchpad/e2e/tools
RUN="$1"; M="mysql --no-defaults -h127.0.0.1 -uragnarok -pragnarok ragnarok"
rm -f "$RUN"/log/*.leaks
bash "$E/srv.sh" stop "$RUN" > /dev/null; bash "$E/srv.sh" start "$RUN" | tail -1
(cd "$E" && timeout 60 python3 -I brkleak_e2e.py /root/BornRok/src/net/PacketTable.cpp)
sleep 2
bash "$E/srv.sh" stop "$RUN" > /dev/null
lk=0
for f in login char map; do
	if grep -aq "No memory leaks found" "$RUN/$f.out"; then echo "ok   $f: no memory leaks"
	else echo "FAIL $f: memory leaks"; sed 's/^[0-9]* : //; s/ size [0-9]*//' "$RUN/log/$f-server_sql.leaks" 2>/dev/null | sort | uniq -c | sort -rn | head; lk=1; fi
done
[ $lk = 0 ] && echo "LEAKS: NONE" || echo "LEAKS FOUND"
