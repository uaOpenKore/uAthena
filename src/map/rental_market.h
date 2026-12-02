// Copyright (c) uAthena / bornrok.com
// [rentmarket] Equipment rental between players (Doc/rental_market.md).
#ifndef _RENTAL_MARKET_H_
#define _RENTAL_MARKET_H_

struct map_session_data;

unsigned int rental_market_free_tag(unsigned int t);
int rental_market_expire(struct map_session_data* sd, int i);

#endif /* _RENTAL_MARKET_H_ */
