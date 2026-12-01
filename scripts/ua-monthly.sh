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

# 2. Backup of both databases (the log tables may be in ragnarok or in log), checked before anything is
#    deleted: mysqldump writes "-- Dump completed" as its last line only when the whole dump went through.
#    Kept in /root/backup, the last 6.
BK=/root/backup
mkdir -p "$BK"
F="$BK/rag_backup_$(date +%F).sql.gz"
DBS=$(mysql -N -e "SELECT schema_name FROM information_schema.schemata WHERE schema_name IN ('ragnarok','log')")
if [ -z "$DBS" ] || ! mysqldump --single-transaction --routines --triggers --databases $DBS | gzip > "$F" \
		|| ! zcat "$F" | tail -n 1 | grep -q '^-- Dump completed'; then
	echo "BACKUP FAILED - nothing truncated, no update, no reboot; starting the game again"
	systemctl start uAthena.target
	exit 1
fi
echo "backup: $F ($(du -h "$F" | cut -f1))"
ls -1t "$BK"/rag_backup_*.sql.gz | tail -n +7 | xargs -r rm -f

# 3. Log tables: whichever of them exist, in either database.
for t in $(mysql -N -e "SELECT CONCAT(table_schema,'.',table_name) FROM information_schema.tables
		WHERE table_schema IN ('ragnarok','log') AND table_name IN ('charlog','loginlog','login_error',
		'interlog','picklog','zenylog','mvplog','branchlog','atcommandlog','npclog','chatlog','droplog',
		'presentlog','producelog','refinelog','tradelog','vendlog')"); do
	mysql -e "TRUNCATE TABLE $t" && echo "truncated $t"
done
mariadb-check --optimize --databases $DBS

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
