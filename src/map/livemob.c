// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
//
// See livemob.h. [perf]

#include "livemob.h"

#include <string.h>

#ifdef LIVEMOB_TEST
#include <stdlib.h>
#define aMalloc(n)     malloc(n)
#define aRealloc(p,n)  realloc((p),(n))
#define aFree(p)       free(p)
extern int map_freeblock_lock(void);
extern int map_freeblock_unlock(void);
#else
#include "../common/cbasetypes.h"
#include "../common/malloc.h"
#include "map.h"   // struct block_list, struct mob_data, map_freeblock_lock/unlock
#endif

#include "livelist.h"

#define LIVEMOB_PREFETCH_AHEAD 4	// [perf] iterations to prefetch ahead in the AI scan
#define MOBIDX(bl) (((struct mob_data*)(bl))->livemob_idx)

static int* mob_idx(struct block_list* bl) { return &((struct mob_data*)bl)->livemob_idx; }
static int* mob_in(struct block_list* bl) { return &((struct mob_data*)bl)->livemob_in; }
static struct livelist mobs = { NULL, 0, 0, NULL, 0, mob_idx, mob_in };

void livemob_init(void) {}
void livemob_final(void) { livelist_final(&mobs); }
void livemob_add(struct block_list *bl) { if (bl) livelist_add(&mobs, bl, bl->m); }
void livemob_remove(struct block_list *bl) { if (bl) livelist_remove(&mobs, bl); }
void livemob_moved(struct block_list *bl) { livelist_moved(&mobs, bl, bl->m); }

void livemob_foreach(int (*func)(DBKey, void*, va_list), va_list ap)
{
	int i, n;
	struct block_list **livemob_snap;

	if (func == NULL || (n = livelist_snapshot(&mobs)) == 0)
		return;
	livemob_snap = mobs.snap;

	// Defer mob frees triggered by the AI so snapshot pointers stay valid.
	map_freeblock_lock();
	for (i = 0; i < n; i++) {
		struct block_list *bl = livemob_snap[i];
		DBKey key;
		// [perf] Mobs are scattered heap allocations, so each MOBIDX()/AI deref is a
		// cache miss. Prefetch a few entries ahead to overlap the miss with the
		// current mob's AI work (memory-latency-bound under 20k mobs / mob_ai&0x20).
		if (i + LIVEMOB_PREFETCH_AHEAD < n)
			__builtin_prefetch(livemob_snap[i + LIVEMOB_PREFETCH_AHEAD], 0, 1);
		if (MOBIDX(bl) < 0)             // removed from the index during this pass
			continue;
		key.i = bl->id;
		{ va_list apc; va_copy(apc, ap); func(key, bl, apc); va_end(apc); }
	}
	map_freeblock_unlock();
}

int livemob_count(int m) { return livelist_count(&mobs, m); }

void livemob_foreach_map(int m, int (*func)(struct block_list*, va_list), ...)
{
	struct block_list** snap;
	int i, n = livelist_snapshot_map(&mobs, m, &snap);
	va_list ap;

	if (n == 0)
		return;
	va_start(ap, func);
	map_freeblock_lock();
	for (i = 0; i < n; i++) {
		if (i + LIVEMOB_PREFETCH_AHEAD < n)
			__builtin_prefetch(snap[i + LIVEMOB_PREFETCH_AHEAD], 0, 1);
		if (MOBIDX(snap[i]) >= 0) { // else removed during this pass
			va_list apc;
			va_copy(apc, ap);
			func(snap[i], apc);
			va_end(apc);
		}
	}
	map_freeblock_unlock();
	va_end(ap);
}
