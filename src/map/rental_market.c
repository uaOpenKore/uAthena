// Copyright (c) uAthena / bornrok.com
// [rentmarket] Equipment rental between players, TXT version (Doc/rental_market.md).
// The TXT server has no SQL: the map-server keeps the listings, the owners' income and the deposits owed to
// offline renters in memory and in save/rental_market.txt (written after every change). The Rental Broker
// works through script commands instead of query_sql. One difference from the SQL version: a renter who is
// offline when the paid day ends does not pay the next day; the rental ends then (the listing is free again)
// and the deposit is paid at the renter's next login, minus the repair when the copy comes back broken.
#include "../common/cbasetypes.h"
#include "../common/malloc.h"
#include "../common/showmsg.h"
#include "../common/strlib.h"
#include "../common/timer.h"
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

static char rental_txt[1024] = "save/rental_market.txt";

static struct rental_listing* rl = NULL;
static int rl_n = 0, rl_max = 0, rl_next_id = 1;
struct rental_payout { int char_id; long long zeny; };
static struct rental_payout* rp = NULL;
static int rp_n = 0, rp_max = 0;
struct rental_refund { int char_id; unsigned int tag; int deposit; };
static struct rental_refund* rr = NULL;
static int rr_n = 0, rr_max = 0;

static void rental_save(void)
{
	char tmp[1100];
	FILE* fp;
	int i;
	snprintf(tmp, sizeof(tmp), "%s.tmp", rental_txt);
	if ((fp = fopen(tmp, "w")) == NULL) {
		ShowError("[RENTAL] %s could not be written.\n", tmp);
		return;
	}
	fprintf(fp, "N\t%d\n", rl_next_id);
	for (i = 0; i < rl_n; i++) {
		struct rental_listing* l = &rl[i];
		fprintf(fp, "L\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%u\t%u\t%u\t%u\t%u\t%s\n",
			l->id, l->owner_cid, l->owner_aid, l->nameid, l->refine, l->card[0], l->card[1], l->card[2], l->card[3],
			l->price, l->deposit, l->max_days, l->extendable, l->status, l->renter_cid, l->renter_aid,
			l->tag, l->start, l->paid, l->booked, l->created, l->owner_name);
	}
	for (i = 0; i < rp_n; i++)
		if (rp[i].zeny > 0)
			fprintf(fp, "P\t%d\t%lld\n", rp[i].char_id, rp[i].zeny);
	for (i = 0; i < rr_n; i++)
		fprintf(fp, "R\t%d\t%u\t%d\n", rr[i].char_id, rr[i].tag, rr[i].deposit);
	fclose(fp);
	if (rename(tmp, rental_txt) != 0)
		ShowError("[RENTAL] %s could not be replaced.\n", rental_txt);
}

static struct rental_listing* rl_add(void)
{
	if (rl_n == rl_max) {
		rl_max = rl_max ? rl_max * 2 : 64;
		RECREATE(rl, struct rental_listing, rl_max);
	}
	memset(&rl[rl_n], 0, sizeof(rl[0]));
	return &rl[rl_n++];
}

static void rental_load(void)
{
	char line[1024];
	FILE* fp = fopen(rental_txt, "r");
	if (fp == NULL)
		return;
	while (fgets(line, sizeof(line), fp)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (line[0] == 'N') {
			rl_next_id = atoi(line + 2);
		} else if (line[0] == 'L') {
			struct rental_listing* l = rl_add();
			int c[4];
			char name[NAME_LENGTH * 2] = "";
			if (sscanf(line + 2, "%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%u\t%u\t%u\t%u\t%u\t%47[^\n]",
				&l->id, &l->owner_cid, &l->owner_aid, &l->nameid, &l->refine, &c[0], &c[1], &c[2], &c[3],
				&l->price, &l->deposit, &l->max_days, &l->extendable, &l->status, &l->renter_cid, &l->renter_aid,
				&l->tag, &l->start, &l->paid, &l->booked, &l->created, name) < 21) {
				rl_n--;
				ShowWarning("[RENTAL] %s: bad line skipped: %s\n", rental_txt, line);
				continue;
			}
			l->card[0] = c[0]; l->card[1] = c[1]; l->card[2] = c[2]; l->card[3] = c[3];
			safestrncpy(l->owner_name, name, sizeof(l->owner_name));
			if (l->id >= rl_next_id) rl_next_id = l->id + 1;
		} else if (line[0] == 'P') {
			int cid; long long z;
			if (sscanf(line + 2, "%d\t%lld", &cid, &z) == 2) rental_market_payout_add(cid, z);
		} else if (line[0] == 'R') {
			if (rr_n == rr_max) { rr_max = rr_max ? rr_max * 2 : 16; RECREATE(rr, struct rental_refund, rr_max); }
			if (sscanf(line + 2, "%d\t%u\t%d", &rr[rr_n].char_id, &rr[rr_n].tag, &rr[rr_n].deposit) == 3) rr_n++;
		}
	}
	fclose(fp);
	ShowStatus("[RENTAL] rental market: %d listings, %d payouts, %d deposits owed (%s).\n", rl_n, rp_n, rr_n, rental_txt);
}

struct rental_listing* rental_market_get(int id)
{
	int i;
	for (i = 0; i < rl_n; i++)
		if (rl[i].id == id)
			return &rl[i];
	return NULL;
}

int rental_market_count(void) { return rl_n; }
struct rental_listing* rental_market_at(int i) { return i >= 0 && i < rl_n ? &rl[i] : NULL; }

void rental_market_changed(void) { rental_save(); }

struct rental_listing* rental_market_add(void)
{
	struct rental_listing* l = rl_add();
	l->id = rl_next_id++;
	return l;
}

int rental_market_remove(int id)
{
	int i;
	for (i = 0; i < rl_n; i++)
		if (rl[i].id == id) {
			rl[i] = rl[--rl_n];
			rental_save();
			return 1;
		}
	return 0;
}

void rental_market_payout_add(int char_id, long long zeny)
{
	int i;
	for (i = 0; i < rp_n; i++)
		if (rp[i].char_id == char_id) { rp[i].zeny += zeny; return; }
	if (rp_n == rp_max) { rp_max = rp_max ? rp_max * 2 : 32; RECREATE(rp, struct rental_payout, rp_max); }
	rp[rp_n].char_id = char_id; rp[rp_n].zeny = zeny; rp_n++;
}

long long rental_market_payout_get(int char_id)
{
	int i;
	for (i = 0; i < rp_n; i++)
		if (rp[i].char_id == char_id) return rp[i].zeny;
	return 0;
}

/// A tag (expire time) no running rental and no owed deposit uses, at or after t.
unsigned int rental_market_free_tag(unsigned int t)
{
	int i, used;
	do {
		used = 0;
		for (i = 0; i < rl_n && !used; i++) if (rl[i].status && rl[i].tag == t) used = 1;
		for (i = 0; i < rr_n && !used; i++) if (rr[i].tag == t) used = 1;
		if (used) t++;
	} while (used);
	return t;
}

static void rental_name(struct item* it, char* name, size_t n)
{
	struct item_data* id = itemdb_exists(it->nameid);
	if (it->refine) snprintf(name, n, "+%d %s", it->refine, id ? id->jname : "?");
	else safestrncpy(name, id ? id->jname : "?", n);
}

/// The copy at inventory index i has reached its expire time. 1 = another day was paid and the copy lives on;
/// 0 = not a market rental, or the rental ended now (the caller removes the copy).
int rental_market_expire(struct map_session_data* sd, int i)
{
	char name[ITEM_NAME_LENGTH + 32], msg[256];
	struct item* it = &sd->status.inventory[i];
	unsigned int tag = it->expire_time;
	struct rental_listing* l = NULL;
	int k;

	for (k = 0; k < rl_n; k++)
		if (rl[k].status && rl[k].renter_cid == sd->status.char_id && rl[k].tag == tag) { l = &rl[k]; break; }
	rental_name(it, name, sizeof(name));
	if (l == NULL) {
		// the rental already ended while the renter was offline: the deposit owed comes now
		for (k = 0; k < rr_n; k++)
			if (rr[k].char_id == sd->status.char_id && rr[k].tag == tag) {
				int back = rr[k].deposit - (it->attribute ? RENTAL_REPAIR_PRICE : 0);
				rr[k] = rr[--rr_n];
				rental_save();
				if (back > 0) pc_getzeny(sd, back);
				ShowInfo("[RENTAL] char %d: the rental ended offline, deposit back %d at login.\n", sd->status.char_id, back > 0 ? back : 0);
				snprintf(msg, sizeof(msg), "Rental: the booking of %s has ended.", name);
				clif_disp_onlyself(sd, msg, strlen(msg));
				break;
			}
		return 0;
	}
	if (l->booked > tag && sd->status.zeny >= l->price) {
		unsigned int nt = rental_market_free_tag(tag + 86400);
		pc_payzeny(sd, l->price);
		l->tag = l->paid = it->expire_time = nt;
		rental_market_payout_add(l->owner_cid, l->price - l->price * RENTAL_FEE_PERCENT / 100);
		rental_save();
		ShowInfo("[RENTAL] listing %d: char %d paid %d zeny in game, the copy lasts until %u.\n", l->id, sd->status.char_id, l->price, nt);
		snprintf(msg, sizeof(msg), "Rental: %d zeny paid for one more day of %s.", l->price, name);
		clif_disp_onlyself(sd, msg, strlen(msg));
		return 1;
	}
	{
		int back = l->deposit - (it->attribute ? RENTAL_REPAIR_PRICE : 0);
		bool money = l->booked > tag;
		ShowInfo("[RENTAL] listing %d: the rental of char %d ended in game (%s), deposit back %d.\n", l->id, sd->status.char_id,
			money ? "not enough zeny" : "booking over", back > 0 ? back : 0);
		l->status = 0; l->renter_cid = l->renter_aid = 0; l->tag = l->start = l->paid = l->booked = 0;
		rental_save();
		if (back > 0) pc_getzeny(sd, back);
		snprintf(msg, sizeof(msg), money ? "Rental: not enough zeny for %s, the rental has ended." : "Rental: the booking of %s has ended.", name);
		clif_disp_onlyself(sd, msg, strlen(msg));
	}
	return 0;
}

/// Ends the rentals whose paid day is over while their renter is not on this map-server: the listing is free
/// again, the deposit is owed until the renter's copy expires at the next login.
static int rental_market_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	unsigned int now = (unsigned int)time(NULL);
	int i, changed = 0;
	for (i = 0; i < rl_n; i++) {
		struct rental_listing* l = &rl[i];
		if (!l->status || l->paid > now || map_charid2sd(l->renter_cid) != NULL)
			continue;
		if (rr_n == rr_max) { rr_max = rr_max ? rr_max * 2 : 16; RECREATE(rr, struct rental_refund, rr_max); }
		rr[rr_n].char_id = l->renter_cid; rr[rr_n].tag = l->tag; rr[rr_n].deposit = l->deposit; rr_n++;
		ShowInfo("[RENTAL] listing %d: the paid day of offline char %d is over, the rental ended.\n", l->id, l->renter_cid);
		l->status = 0; l->renter_cid = l->renter_aid = 0; l->tag = l->start = l->paid = l->booked = 0;
		changed = 1;
	}
	if (changed)
		rental_save();
	return 0;
}

void do_init_rental_market(void)
{
	rental_load();
	add_timer_func_list(rental_market_timer, "rental_market_timer");
	add_timer_interval(gettick() + 60*1000, rental_market_timer, 0, 0, 60*1000);
}

void do_final_rental_market(void)
{
	rental_save();
	aFree(rl); aFree(rp); aFree(rr);
	rl = NULL; rp = NULL; rr = NULL;
	rl_n = rl_max = rp_n = rp_max = rr_n = rr_max = 0;
}
