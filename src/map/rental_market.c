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
#include "map.h"
#include "clif.h"
#include "itemdb.h"
#include "pc.h"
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

/// The copy at inventory index i has reached its expire time. 1 = another day was paid and the copy lives on;
/// 0 = not a market rental, or the rental ended now (the caller removes the copy).
int rental_market_expire(struct map_session_data* sd, int i)
{
	char q[512], name[ITEM_NAME_LENGTH + 32], msg[256];
	MYSQL_RES* res;
	MYSQL_ROW row;
	struct item* it = &sd->status.inventory[i];
	struct item_data* id = itemdb_exists(it->nameid);
	int lid, price, deposit, owner;
	unsigned int tag = it->expire_time, booked;

	snprintf(q, sizeof(q), "SELECT `id`, `price_day`, `deposit`, `booked_until`, `owner_char_id` FROM `rental_listing`"
		" WHERE `status` = 1 AND `renter_char_id` = '%d' AND `tag` = '%u'", sd->status.char_id, tag);
	if (!rm_query(q) || (res = mysql_store_result(&mmysql_handle)) == NULL)
		return 0;
	if ((row = mysql_fetch_row(res)) == NULL) {
		mysql_free_result(res);
		return 0; // an ordinary rental (a box item), or no longer this rental: it just ends
	}
	lid = atoi(row[0]); price = atoi(row[1]); deposit = atoi(row[2]); booked = (unsigned int)strtoul(row[3], NULL, 10);
	owner = atoi(row[4]);
	mysql_free_result(res);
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
		return 0;
	}
	// the end: free the listing (only if it is still this rental), give the deposit back
	snprintf(q, sizeof(q), "UPDATE `rental_listing` SET `status` = 0, `renter_char_id` = 0, `renter_account_id` = 0, `tag` = 0,"
		" `rent_start` = 0, `paid_until` = 0, `booked_until` = 0 WHERE `id` = '%d' AND `tag` = '%u' AND `status` = 1", lid, tag);
	if (rm_query(q) && mysql_affected_rows(&mmysql_handle) == 1) {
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
