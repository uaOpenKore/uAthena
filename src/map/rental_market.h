// Copyright (c) uAthena / bornrok.com
// [rentmarket] Equipment rental between players, TXT version (Doc/rental_market.md).
#ifndef _RENTAL_MARKET_H_
#define _RENTAL_MARKET_H_

#include "../common/mmo.h"

struct map_session_data;

struct rental_listing {
	int id, owner_cid, owner_aid, nameid, refine;
	short card[MAX_SLOTS];
	int price, deposit, max_days, extendable, status, renter_cid, renter_aid;
	unsigned int tag, start, paid, booked, created;
	char owner_name[NAME_LENGTH];
};

unsigned int rental_market_free_tag(unsigned int t);
int rental_market_expire(struct map_session_data* sd, int i);

struct rental_listing* rental_market_get(int id);
int rental_market_count(void);
struct rental_listing* rental_market_at(int i);
struct rental_listing* rental_market_add(void);
int rental_market_remove(int id);
void rental_market_changed(void);
void rental_market_payout_add(int char_id, long long zeny);
long long rental_market_payout_get(int char_id);

void do_init_rental_market(void);
void do_final_rental_market(void);

#endif /* _RENTAL_MARKET_H_ */
