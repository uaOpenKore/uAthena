// Copyright (c) uAthena / bornrok.com
// [rentmarket] Equipment rental between players: the tables and the offline side (Doc/rental_market.md).
// The original item stays in `rental_listing`; the renter carries a copy whose expire_time is the end of the paid
// day (the rental's `tag`). When that time comes and the renter is NOT in game, this sweep does what the
// map-server does for an online renter (rental_market.c): pays another day from `char`.`zeny` and moves the
// copy's expire_time on, or ends the rental (the copy row goes, the deposit minus the repair of a broken copy
// comes back). It touches a character's rows only when the game holds them in no memory (char_rental_char_free).
// Listings of characters that are gone (deleted, archived) go to their account's Kafra storage.
#include "../common/cbasetypes.h"
#include "../common/mmo.h"
#include "../common/timer.h"
#include "../common/showmsg.h"
#include "../common/strlib.h"
#include "../common/sqlarchive.h"
#include "char.h"
#include "char_read.h"
#include "char_rental.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// char.c
int char_archive_account_busy(int account_id);
int char_rental_char_free(int account_id, int char_id);

#define RENTAL_FEE_PERCENT 2      // the exchange keeps 2% of every day paid (as rental_market.c)
#define RENTAL_REPAIR_PRICE 5000  // the Repairman's price, paid from the deposit for a broken copy

static int rm_enabled = 1;
static int rm_interval = 60; // seconds between sweeps
static int rm_batch = 50;    // listings per sweep
static bool rm_table = false;

int char_rental_config(const char* w1, const char* w2)
{
	if (strcmpi(w1, "rental_market") == 0) rm_enabled = atoi(w2);
	else if (strcmpi(w1, "rental_market_interval") == 0) rm_interval = atoi(w2);
	else if (strcmpi(w1, "rental_market_batch") == 0) rm_batch = atoi(w2);
	else return 0;
	return 1;
}

// One number; def when there is no row, RM_DBERROR when the query failed.
#define RM_DBERROR (-2)
static long long rm_ll(const char* q, long long def)
{
	MYSQL_RES* res;
	MYSQL_ROW row;
	long long v = def;
	if (!sqlarc_query(&mysql_handle, q) || (res = mysql_store_result(&mysql_handle)) == NULL)
		return RM_DBERROR;
	if ((row = mysql_fetch_row(res)) != NULL && row[0])
		v = strtoll(row[0], NULL, 10);
	mysql_free_result(res);
	return v;
}

static unsigned int rm_free_tag(unsigned int t)
{
	char q[128];
	int i;
	for (i = 0; i < 1000; i++, t++) {
		snprintf(q, sizeof(q), "SELECT COUNT(*) FROM `rental_listing` WHERE `tag` = '%u'", t);
		if (rm_ll(q, 1) == 0)
			return t;
	}
	return t;
}

struct rm_row { int id, owner, renter, renter_acc, nameid, price, deposit; unsigned int tag, booked; };

// One rental whose paid day is over and whose renter is offline. 1 = handled, 0 = busy / try later.
static int rm_due(const struct rm_row* r)
{
	char q[512];
	MYSQL_RES* res;
	MYSQL_ROW row;
	long long zeny;
	unsigned long long inv_id = 0; // inventory.id can be above INT_MAX
	int broken = 0;

	if (!char_rental_char_free(r->renter_acc, r->renter))
		return 0; // in game: the map-server does it when the copy expires there
	zeny = rm_ll((snprintf(q, sizeof(q), "SELECT `zeny` FROM `%s` WHERE `char_id` = '%d'", char_db, r->renter), q), -1);
	if (zeny == RM_DBERROR)
		return 0; // not "the renter is gone": that would keep the deposit
	snprintf(q, sizeof(q), "SELECT `id`, `attribute` FROM `%s` WHERE `char_id` = '%d' AND `nameid` = '%d' AND `expire_time` = '%u' LIMIT 1",
		inventory_db, r->renter, r->nameid, r->tag);
	if (!sqlarc_query(&mysql_handle, q) || (res = mysql_store_result(&mysql_handle)) == NULL)
		return 0; // not "no copy left": that would end the rental and leave the copy
	if ((row = mysql_fetch_row(res)) != NULL) { inv_id = strtoull(row[0], NULL, 10); broken = atoi(row[1]) ? 1 : 0; }
	mysql_free_result(res);
	if (zeny >= 0 && inv_id && r->booked > r->tag && zeny >= r->price) {
		unsigned int nt = rm_free_tag(r->tag + 86400);
		if (!sqlarc_query(&mysql_handle, "START TRANSACTION"))
			return 0;
		snprintf(q, sizeof(q), "UPDATE `rental_listing` SET `tag` = '%u', `paid_until` = '%u' WHERE `id` = '%d' AND `tag` = '%u' AND `status` = 1",
			nt, nt, r->id, r->tag);
		if (!sqlarc_query(&mysql_handle, q) || mysql_affected_rows(&mysql_handle) != 1) { sqlarc_query(&mysql_handle, "ROLLBACK"); return 1; }
		snprintf(q, sizeof(q), "UPDATE `%s` SET `zeny` = `zeny` - '%d' WHERE `char_id` = '%d' AND `zeny` >= '%d'", char_db, r->price, r->renter, r->price);
		if (!sqlarc_query(&mysql_handle, q) || mysql_affected_rows(&mysql_handle) != 1) { sqlarc_query(&mysql_handle, "ROLLBACK"); return 0; }
		snprintf(q, sizeof(q), "UPDATE `%s` SET `expire_time` = '%u' WHERE `id` = '%llu'", inventory_db, nt, inv_id);
		if (!sqlarc_query(&mysql_handle, q) || mysql_affected_rows(&mysql_handle) != 1) { sqlarc_query(&mysql_handle, "ROLLBACK"); return 0; }
		snprintf(q, sizeof(q), "INSERT INTO `rental_payout` (`char_id`, `zeny`) VALUES ('%d', '%d') ON DUPLICATE KEY UPDATE `zeny` = `zeny` + VALUES(`zeny`)",
			r->owner, r->price - r->price * RENTAL_FEE_PERCENT / 100);
		if (!sqlarc_query(&mysql_handle, q)) { sqlarc_query(&mysql_handle, "ROLLBACK"); return 0; }
		if (!sqlarc_query(&mysql_handle, "COMMIT"))
			return 0;
		ShowInfo("[RENTAL] listing %d: char %d paid %d zeny offline, the copy lasts until %u.\n", r->id, r->renter, r->price, nt);
		return 1;
	}
	// the end: free the listing, drop the copy, give the deposit back (minus the repair of a broken copy)
	if (!sqlarc_query(&mysql_handle, "START TRANSACTION"))
		return 0;
	snprintf(q, sizeof(q), "UPDATE `rental_listing` SET `status` = 0, `renter_char_id` = 0, `renter_account_id` = 0, `tag` = 0,"
		" `rent_start` = 0, `paid_until` = 0, `booked_until` = 0 WHERE `id` = '%d' AND `tag` = '%u' AND `status` = 1", r->id, r->tag);
	if (!sqlarc_query(&mysql_handle, q) || mysql_affected_rows(&mysql_handle) != 1) { sqlarc_query(&mysql_handle, "ROLLBACK"); return 1; }
	if (inv_id) {
		snprintf(q, sizeof(q), "DELETE FROM `%s` WHERE `id` = '%llu'", inventory_db, inv_id);
		if (!sqlarc_query(&mysql_handle, q)) { sqlarc_query(&mysql_handle, "ROLLBACK"); return 0; }
	}
	if (zeny >= 0 && r->deposit - (broken ? RENTAL_REPAIR_PRICE : 0) > 0) {
		snprintf(q, sizeof(q), "UPDATE `%s` SET `zeny` = LEAST(`zeny` + '%d', '%d') WHERE `char_id` = '%d'",
			char_db, r->deposit - (broken ? RENTAL_REPAIR_PRICE : 0), MAX_ZENY, r->renter);
		if (!sqlarc_query(&mysql_handle, q)) { sqlarc_query(&mysql_handle, "ROLLBACK"); return 0; }
	}
	if (!sqlarc_query(&mysql_handle, "COMMIT"))
		return 0;
	ShowInfo("[RENTAL] listing %d: the rental of char %d ended offline (%s).\n", r->id, r->renter,
		zeny < 0 ? "the renter is gone" : !inv_id ? "no copy left" : r->booked > r->tag ? "not enough zeny" : "booking over");
	return 1;
}

// A free listing whose owner character is gone (deleted or archived): the item goes to the Kafra storage of
// the owner's account, when that account is not on the server.
static void rm_orphans(void)
{
	char q[768];
	MYSQL_RES* res;
	MYSQL_ROW row;
	int ids[20], accs[20], n = 0, i;
	snprintf(q, sizeof(q), "SELECT l.`id`, l.`owner_account_id` FROM `rental_listing` l LEFT JOIN `%s` c ON c.`char_id` = l.`owner_char_id`"
		" WHERE l.`status` = 0 AND c.`char_id` IS NULL LIMIT 20", char_db);
	if (!sqlarc_query(&mysql_handle, q) || (res = mysql_store_result(&mysql_handle)) == NULL)
		return;
	while ((row = mysql_fetch_row(res)) != NULL && n < 20) { ids[n] = atoi(row[0]); accs[n] = atoi(row[1]); n++; }
	mysql_free_result(res);
	for (i = 0; i < n; i++) {
		if (char_archive_account_busy(accs[i]))
			continue;
		snprintf(q, sizeof(q), "SELECT COUNT(*) FROM `%s` WHERE `account_id` = '%d'", storage_db, accs[i]);
		{
			long long have = rm_ll(q, MAX_STORAGE);
			if (have < 0 || have >= MAX_STORAGE)
				continue;
		}
		if (!sqlarc_query(&mysql_handle, "START TRANSACTION"))
			return;
		snprintf(q, sizeof(q), "INSERT INTO `%s` (`account_id`, `nameid`, `amount`, `identify`, `refine`, `attribute`, `card0`, `card1`, `card2`, `card3`)"
			" SELECT `owner_account_id`, `nameid`, 1, 1, `refine`, 0, `card0`, `card1`, `card2`, `card3` FROM `rental_listing` WHERE `id` = '%d' AND `status` = 0",
			storage_db, ids[i]);
		if (!sqlarc_query(&mysql_handle, q) || mysql_affected_rows(&mysql_handle) != 1) { sqlarc_query(&mysql_handle, "ROLLBACK"); continue; }
		snprintf(q, sizeof(q), "DELETE FROM `rental_listing` WHERE `id` = '%d' AND `status` = 0", ids[i]);
		if (!sqlarc_query(&mysql_handle, q) || mysql_affected_rows(&mysql_handle) != 1) { sqlarc_query(&mysql_handle, "ROLLBACK"); continue; }
		if (!sqlarc_query(&mysql_handle, "COMMIT"))
			return;
		cread_touch(CREAD_STORAGE, accs[i]); // [cread]
		ShowInfo("[RENTAL] listing %d: its owner is gone, the item went to the Kafra storage of account %d.\n", ids[i], accs[i]);
	}
}

static void rm_run_all(void)
{
	char q[512];
	MYSQL_RES* res;
	MYSQL_ROW row;
	struct rm_row rows[200];
	int n = 0, i, batch = rm_batch > 0 && rm_batch <= 200 ? rm_batch : 50;
	snprintf(q, sizeof(q), "SELECT `id`, `owner_char_id`, `renter_char_id`, `renter_account_id`, `nameid`, `price_day`, `deposit`, `tag`, `booked_until`"
		" FROM `rental_listing` WHERE `status` = 1 AND `paid_until` <= '%u' ORDER BY `paid_until` LIMIT %d", (unsigned int)time(NULL), batch);
	if (!sqlarc_query(&mysql_handle, q) || (res = mysql_store_result(&mysql_handle)) == NULL)
		return;
	while ((row = mysql_fetch_row(res)) != NULL && n < batch) {
		rows[n].id = atoi(row[0]); rows[n].owner = atoi(row[1]); rows[n].renter = atoi(row[2]); rows[n].renter_acc = atoi(row[3]);
		rows[n].nameid = atoi(row[4]); rows[n].price = atoi(row[5]); rows[n].deposit = atoi(row[6]);
		rows[n].tag = (unsigned int)strtoul(row[7], NULL, 10); rows[n].booked = (unsigned int)strtoul(row[8], NULL, 10);
		n++;
	}
	mysql_free_result(res);
	for (i = 0; i < n; i++)
		rm_due(&rows[i]);
	rm_orphans();
}

static int char_rental_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	static int busy = 0;
	char q[512];
	if (!rm_table || !rm_enabled)
		return 0;
	snprintf(q, sizeof(q), "(SELECT 1 FROM `rental_listing` WHERE `status` = 1 AND `paid_until` <= '%u' LIMIT 1) UNION ALL"
		" (SELECT 1 FROM `rental_listing` l LEFT JOIN `%s` c ON c.`char_id` = l.`owner_char_id` WHERE l.`status` = 0 AND c.`char_id` IS NULL LIMIT 1)",
		(unsigned int)time(NULL), char_db);
	cread_if_any(&busy, q, rm_run_all);
	return 0;
}

void char_rental_init(void)
{
	if (!rm_enabled)
		return;
	rm_table = sqlarc_query(&mysql_handle,
		"CREATE TABLE IF NOT EXISTS `rental_listing` ("
		" `id` INT UNSIGNED NOT NULL AUTO_INCREMENT, `owner_char_id` INT UNSIGNED NOT NULL DEFAULT '0', `owner_account_id` INT UNSIGNED NOT NULL DEFAULT '0',"
		" `nameid` INT NOT NULL DEFAULT '0', `refine` TINYINT UNSIGNED NOT NULL DEFAULT '0',"
		" `card0` SMALLINT NOT NULL DEFAULT '0', `card1` SMALLINT NOT NULL DEFAULT '0', `card2` SMALLINT NOT NULL DEFAULT '0', `card3` SMALLINT NOT NULL DEFAULT '0',"
		" `price_day` INT UNSIGNED NOT NULL DEFAULT '0', `deposit` INT UNSIGNED NOT NULL DEFAULT '0', `max_days` TINYINT UNSIGNED NOT NULL DEFAULT '1',"
		" `extendable` TINYINT NOT NULL DEFAULT '0', `status` TINYINT NOT NULL DEFAULT '0',"
		" `renter_char_id` INT UNSIGNED NOT NULL DEFAULT '0', `renter_account_id` INT UNSIGNED NOT NULL DEFAULT '0', `tag` INT UNSIGNED NOT NULL DEFAULT '0',"
		" `rent_start` INT UNSIGNED NOT NULL DEFAULT '0', `paid_until` INT UNSIGNED NOT NULL DEFAULT '0', `booked_until` INT UNSIGNED NOT NULL DEFAULT '0',"
		" `created` INT UNSIGNED NOT NULL DEFAULT '0',"
		" PRIMARY KEY (`id`), KEY `owner` (`owner_char_id`), KEY `renter` (`renter_char_id`), KEY `due` (`status`, `paid_until`), KEY `tag` (`tag`)"
		") ENGINE=InnoDB") != 0
	&& sqlarc_query(&mysql_handle,
		"CREATE TABLE IF NOT EXISTS `rental_payout` ("
		" `char_id` INT UNSIGNED NOT NULL, `zeny` BIGINT NOT NULL DEFAULT '0', PRIMARY KEY (`char_id`)"
		") ENGINE=InnoDB") != 0;
	if (!rm_table) {
		ShowError("[RENTAL] the rental tables could not be made: the offline side of the rental market is off.\n");
		return;
	}
	add_timer_func_list(char_rental_timer, "char_rental_timer");
	add_timer_interval(gettick() + 15*1000, char_rental_timer, 0, 0, (rm_interval > 0 ? rm_interval : 60) * 1000);
	ShowStatus("[RENTAL] rental market: offline days and ends every %d s, up to %d.\n", rm_interval, rm_batch);
}
