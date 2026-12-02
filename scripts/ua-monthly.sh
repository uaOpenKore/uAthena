#!/bin/bash
# Monthly maintenance (1st of the month): stop the game, back up the databases, clear the log tables,
# clean system logs, update the system, reboot. Everything goes to $LOG (kept outside /var/log, which is
# cleaned below). If the backup fails nothing is deleted, the game is started again and there is no reboot.
LOG=/root/ua-monthly.log
exec >>"$LOG" 2>&1
echo "=== $(date '+%F %T') monthly maintenance"
set -u
set -o pipefail  # a pipeline fails when any part fails: mysqldump | gzip must not look fine when mysqldump died

# 1. Stop the game FIRST. An apt upgrade of mariadb-server restarts the database: with the game running its
#    saves fail (2026-11-01: 1132 failed char saves in the night of the monthly update).
GAME="uAlogin.service uAchar.service uAmap.service"
systemctl stop uAthena.target
for i in $(seq 1 90); do systemctl is-active --quiet $GAME || break; sleep 2; done
if systemctl is-active --quiet $GAME; then echo "uAthena did not stop - aborting"; exit 1; fi

# 2. The databases are wherever the game's conf says (on prod another server, 51.77.43.93): a plain "mysql" here
#    talks to the local socket, found nothing and the backup "failed" - the 2026-12-01 run stopped there and
#    restarted the game without a reboot. Host / port / user / password come from conf/inter_athena.conf and
#    conf/import/inter_conf.txt (the import wins), main DB from char_server_*, log DB from log_db_*.
UA="${UA_DIR:-$(cd "$(dirname "$0")/.." && pwd)}"   # the game dir (scripts/..); UA_DIR=... to override
[ -f "$UA/conf/inter_athena.conf" ] || UA=/opt/uathena/bin
conf_val() {  # conf_val <key> -> last value of "<key>: value" in the inter conf + its import
	local v=""
	for f in "$UA/conf/inter_athena.conf" "$UA/conf/import/inter_conf.txt"; do
		[ -f "$f" ] || continue
		grep -q "^[[:space:]]*$1:" "$f" || continue   # a key present in the import wins, even when empty
		v=$(sed -n "s/^[[:space:]]*$1:[[:space:]]*//p" "$f" | sed 's/[[:space:]]*$//' | tail -n 1)
	done
	printf '%s' "$v"
}
make_cnf() {  # make_cnf <file> <host> <port> <user> <password>: client options, readable by root only
	umask 077
	printf '[client]\nhost=%s\nport=%s\nuser=%s\n' "$2" "$3" "$4" > "$1"
	[ -n "$5" ] && printf 'password="%s"\n' "$5" >> "$1"
	return 0
}
CNF_MAIN=$(mktemp); CNF_LOG=$(mktemp)
trap 'rm -f "$CNF_MAIN" "$CNF_LOG"' EXIT
DB_MAIN=$(conf_val char_server_db); DB_LOG=$(conf_val log_db)
make_cnf "$CNF_MAIN" "$(conf_val char_server_ip)" "$(conf_val char_server_port)" "$(conf_val char_server_id)" "$(conf_val char_server_pw)"
make_cnf "$CNF_LOG" "$(conf_val log_db_ip)" "$(conf_val log_db_port)" "$(conf_val log_db_id)" "$(conf_val log_db_pw)"
echo "databases: $DB_MAIN on $(conf_val char_server_ip), $DB_LOG on $(conf_val log_db_ip)"

#    Backup of both databases, checked before anything is deleted: mysqldump writes "-- Dump completed" as its
#    last line only when the whole dump went through. Kept in /root/backup, the last 6.
BK=/root/backup
mkdir -p "$BK"
dump() {  # dump <cnf> <db> <file>
	mysqldump --defaults-file="$1" --single-transaction --routines --triggers --databases "$2" | gzip > "$3" \
		&& zcat "$3" | tail -n 1 | grep -q '^-- Dump completed'
}
F="$BK/rag_backup_$(date +%F).sql.gz"
FL="$BK/rag_log_backup_$(date +%F).sql.gz"
if [ -z "$DB_MAIN" ] || ! dump "$CNF_MAIN" "$DB_MAIN" "$F" || { [ -n "$DB_LOG" ] && ! dump "$CNF_LOG" "$DB_LOG" "$FL"; }; then
	echo "BACKUP FAILED - nothing truncated, no update, no reboot; starting the game again"
	systemctl start uAthena.target
	exit 1
fi
echo "backup: $F ($(du -h "$F" | cut -f1))${DB_LOG:+, $FL ($(du -h "$FL" | cut -f1))}"
ls -1t "$BK"/rag_backup_*.sql.gz | tail -n +7 | xargs -r rm -f
ls -1t "$BK"/rag_log_backup_*.sql.gz 2>/dev/null | tail -n +7 | xargs -r rm -f

# 3. Log tables: whichever of them exist, in either database.
for cnf_db in "$CNF_MAIN:$DB_MAIN" "$CNF_LOG:$DB_LOG"; do
	cnf=${cnf_db%%:*}; db=${cnf_db#*:}
	[ -n "$db" ] || continue
	for t in $(mysql --defaults-file="$cnf" -N -e "SELECT table_name FROM information_schema.tables
			WHERE table_schema='$db' AND table_name IN ('charlog','loginlog','login_error',
			'interlog','picklog','zenylog','mvplog','branchlog','atcommandlog','npclog','chatlog','droplog',
			'presentlog','producelog','refinelog','tradelog','vendlog')"); do
		mysql --defaults-file="$cnf" -e "TRUNCATE TABLE \`$db\`.\`$t\`" && echo "truncated $db.$t"
	done
	mariadb-check --defaults-file="$cnf" --optimize --databases "$db"
done

# 4. System logs.
logrotate -f /etc/logrotate.conf
journalctl --rotate
journalctl --vacuum-size=50M
find /var/log -type f \( -name "*.gz" -o -name "*.1" -o -name "*.old" \) -delete

# 5. Updates, non-interactive: a config-file question would otherwise hang the script with the game stopped.
#    --with-new-pkgs as in "apt upgrade": a new kernel comes as a new package (linux-image-6.1.0-NN), which a
#    plain "apt-get upgrade" holds back.
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get -y --with-new-pkgs -o Dpkg::Options::=--force-confdef -o Dpkg::Options::=--force-confold upgrade

echo "=== $(date '+%F %T') rebooting"
/usr/sbin/reboot
