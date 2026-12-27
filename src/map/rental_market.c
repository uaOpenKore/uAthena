// Copyright (c) uAthena / bornrok.com
// [rentmarket] Equipment rental between players (forum tid=253, S. 2026-12-02, Doc/rental_market.md).
// The original item stays in `rental_listing`; the renter carries a COPY whose expire_time is the end of the paid
// day and doubles as the rental's tag. When an ONLINE renter's copy reaches that time, pc_inventory_rentals asks
// here first: another day is paid from the renter's zeny and the copy lives 24 h longer, or the rental ends (the
// copy goes, the deposit comes back minus the repair of a broken copy). Offline renters are handled by the
// char-server (char_rental.c) the same way, on the database.
#include "../common/cbasetypes.h"
#include "../common/showmsg.h"
#include "../common/strlib.h"
#include "../common/timer.h"
#include "map.h"
#include "clif.h"
#include "itemdb.h"
#include "pc.h"
#include "db_read.h"
#include "rental_market.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RENTAL_FEE_PERCENT 2      // the exchange keeps 2% of every day paid
#define RENTAL_REPAIR_PRICE 5000  // the Repairman's price (npc/merchants/refine.txt): paid from the deposit

static int rm_query(const char* q)
{
	if (mysql_query(&mmysql_handle, q)) {
		ShowSQL("DB error - %s\n", mysql_error(&mmysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__, __LINE__, q);
		return 0;
	}
	return 1;
}

/// A tag (expire time) no other running rental uses, at or after t.
unsigned int rental_market_free_tag(unsigned int t)
{
	char q[256];
	MYSQL_RES* res;
	int i;
	for (i = 0; i < 1000; i++, t++) {
		int used = 1;
		snprintf(q, sizeof(q), "SELECT COUNT(*) FROM `rental_listing` WHERE `tag` = '%u'", t);
		if (!rm_query(q) || (res = mysql_store_result(&mmysql_handle)) == NULL)
			return t;
		{
			MYSQL_ROW row = mysql_fetch_row(res);
			used = row && row[0] && atoi(row[0]) > 0;
		}
		mysql_free_result(res);
		if (!used)
			return t;
	}
	return t;
}

#define RENTAL_AGAIN_MS 3000 // a read that failed, or a listing that changed meanwhile: looked at again this much later

static int rental_market_again(struct map_session_data* sd)
{
	sd->rental_ask_after = gettick() + RENTAL_AGAIN_MS;
	return -1;
}

/// The copy at inventory index i has reached its expire time and `row` is its listing (NULL: it has none). Returns as
/// rental_market_expire. Both writes hold only for the listing as it was read, and each stays together with its zeny.
static int rental_market_settle(struct map_session_data* sd, int i, char** row)
{
	char q[512], name[ITEM_NAME_LENGTH + 32], msg[256];
	struct item* it = &sd->status.inventory[i];
	struct item_data* id = itemdb_exists(it->nameid);
	int lid, price, deposit, owner;
	unsigned int tag = it->expire_time, booked;

	if (row == NULL)
		return 0; // an ordinary rental (a box item), or no longer this rental: it just ends
	lid = atoi(row[0]); price = atoi(row[1]); deposit = atoi(row[2]); booked = (unsigned int)strtoul(row[3], NULL, 10);
	owner = atoi(row[4]);
	if (it->refine) snprintf(name, sizeof(name), "+%d %s", it->refine, id ? id->jname : "?");
	else safestrncpy(name, id ? id->jname : "?", sizeof(name));

	if (booked > tag && sd->status.zeny >= price) {
		unsigned int nt = rental_market_free_tag(tag + 86400);
		snprintf(q, sizeof(q), "UPDATE `rental_listing` SET `tag` = '%u', `paid_until` = '%u' WHERE `id` = '%d' AND `tag` = '%u' AND `status` = 1",
			nt, nt, lid, tag);
		if (rm_query(q) && mysql_affected_rows(&mmysql_handle) == 1) {
			pc_payzeny(sd, price);
			it->expire_time = nt;
			snprintf(q, sizeof(q), "INSERT INTO `rental_payout` (`char_id`, `zeny`) VALUES ('%d', '%d') ON DUPLICATE KEY UPDATE `zeny` = `zeny` + VALUES(`zeny`)",
				owner, price - price * RENTAL_FEE_PERCENT / 100);
			rm_query(q);
			ShowInfo("[RENTAL] listing %d: char %d paid %d zeny in game, the copy lasts until %u.\n", lid, sd->status.char_id, price, nt);
			snprintf(msg, sizeof(msg), "Rental: %d zeny paid for one more day of %s.", price, name);
			clif_disp_onlyself(sd, msg, strlen(msg));
			return 1;
		}
		return rental_market_again(sd);
	}
	// the end: free the listing (only if it is still this rental), give the deposit back
	snprintf(q, sizeof(q), "UPDATE `rental_listing` SET `status` = 0, `renter_char_id` = 0, `renter_account_id` = 0, `tag` = 0,"
		" `rent_start` = 0, `paid_until` = 0, `booked_until` = 0 WHERE `id` = '%d' AND `tag` = '%u' AND `status` = 1"
		" AND `booked_until` = '%u'", lid, tag, booked);
	if (!rm_query(q) || mysql_affected_rows(&mmysql_handle) != 1)
		return rental_market_again(sd); // e.g. the booking was extended meanwhile
	{
		int back = deposit - (it->attribute ? RENTAL_REPAIR_PRICE : 0);
		ShowInfo("[RENTAL] listing %d: the rental of char %d ended in game (%s), deposit back %d.\n", lid, sd->status.char_id,
			booked > tag ? "not enough zeny" : "booking over", back > 0 ? back : 0);
		if (back > 0)
			pc_getzeny(sd, back);
		if (booked > tag)
			snprintf(msg, sizeof(msg), "Rental: not enough zeny for %s, the rental has ended.", name);
		else
			snprintf(msg, sizeof(msg), "Rental: the booking of %s has ended.", name);
		clif_disp_onlyself(sd, msg, strlen(msg));
	}
	return 0;
}

static int rental_ask_seq = 0;

static int rental_ask_find_sub(DBKey key, void* data, va_list ap)
{
	struct map_session_data* sd = (struct map_session_data*)data;
	int seq = va_arg(ap, int);
	struct map_session_data** found = va_arg(ap, struct map_session_data**);
	if (sd->rental_ask == seq)
		*found = sd;
	return 0;
}

// The first column is the tag that was asked for, so the row says which copy it is about; a copy without a listing gives
// one row of NULLs behind the tag (LEFT JOIN).
static void rental_market_read(void* ctx, const AsyncReadResult* res)
{
	struct map_session_data* sd = NULL;
	unsigned int tag;
	int i, r;

	map_foreachpc(rental_ask_find_sub, (int)(intptr_t)ctx, &sd);
	if (sd == NULL)
		return; // gone: the char-server settles the rentals of who is offline
	sd->rental_ask = 0;
	if (res->err || res->nrows < 1 || res->nfields < 6 || res->cell[0] == NULL || sd->bl.prev == NULL) {
		rental_market_again(sd); // the rental timer asks again
		return;
	}
	tag = (unsigned int)strtoul(res->cell[0], NULL, 10);
	for (i = 0; i < MAX_INVENTORY; i++)
		if (sd->status.inventory[i].nameid > 0 && sd->status.inventory[i].expire_time == tag)
			break;
	if (i == MAX_INVENTORY)
		return; // given back meanwhile
	r = rental_market_settle(sd, i, res->cell[1] ? &res->cell[1] : NULL);
	if (r == 0)
		pc_inventory_rental_remove(sd, i);
	if (r >= 0) { // the other copies, and the timer for the next one
		pc_inventory_rental_clear(sd);
		pc_inventory_rentals(sd);
	}
}

/// The copy at inventory index i has reached its expire time. 1 = another day was paid and the copy lives on;
/// 0 = not a market rental, or the rental ended now (the caller removes the copy); -1 = not known yet: the listing is
/// being read (db_read.c) and the copy is settled when it is here, or it is asked again a little later.
int rental_market_expire(struct map_session_data* sd, int i)
{
	char q[768];
	MYSQL_RES* res;
	MYSQL_ROW row;
	int r;
	unsigned int tag = sd->status.inventory[i].expire_time;

	if (sd->rental_ask || (sd->rental_ask_after && DIFF_TICK(sd->rental_ask_after, gettick()) > 0))
		return -1;
	snprintf(q, sizeof(q), "SELECT t.`tag`, l.`id`, l.`price_day`, l.`deposit`, l.`booked_until`, l.`owner_char_id` FROM (SELECT %u AS `tag`) t"
		" LEFT JOIN `rental_listing` l ON l.`status` = 1 AND l.`renter_char_id` = '%d' AND l.`tag` = t.`tag`", tag, sd->status.char_id);
	if (++rental_ask_seq <= 0)
		rental_ask_seq = 1;
	if (dbread_submit(q, rental_market_read, rental_ask_seq)) {
		sd->rental_ask = rental_ask_seq;
		return -1;
	}
	if (!rm_query(q) || (res = mysql_store_result(&mmysql_handle)) == NULL)
		return rental_market_again(sd);
	row = mysql_fetch_row(res);
	r = rental_market_settle(sd, i, row && row[1] ? row + 1 : NULL);
	mysql_free_result(res);
	return r;
}
