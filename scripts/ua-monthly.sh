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

# 2. The databases. Prod's MariaDB is another server: a plain "mysql" here talked to the local socket / root and
#    failed ("Access denied for user 'root'@'51.77.43.93'"), so the 2026-12-01 and 12-02 runs gave up before the
#    reboot. Edit these to the game's DB account (S. 2026-12-02); DB_LOG is skipped when it doesn't exist.
DB_HOST=51.77.43.93
DB_PORT=13306
DB_USER=ragnarok
DB_PASS=ragnarok
DB_MAIN=ragnarok
DB_LOG=log
CNF=$(mktemp)   # the client options in a root-only file: no password on the command line
trap 'rm -f "$CNF"' EXIT
chmod 600 "$CNF"
printf '[client]\nhost=%s\nport=%s\nuser=%s\nskip-ssl\n' "$DB_HOST" "$DB_PORT" "$DB_USER" > "$CNF"
[ -n "$DB_PASS" ] && printf 'password="%s"\n' "$DB_PASS" >> "$CNF"
CNF_MAIN=$CNF; CNF_LOG=$CNF
if ! mysql --defaults-file="$CNF" -N -e "SHOW DATABASES" | grep -qx "$DB_LOG"; then DB_LOG=""; fi
echo "databases: $DB_MAIN${DB_LOG:+ and $DB_LOG} on $DB_HOST:$DB_PORT"

#    Backup of both databases, checked before anything is deleted: mysqldump writes "-- Dump completed" as its
#    last line only when the whole dump went through. Kept in /root, the last 6.
BK=/root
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
