// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
//
// Flat-array index of every live skill_unit — see liveskillunit.h. [perf]

#include <string.h>

#ifdef LIVESKILLUNIT_TEST
// Test build: structs come from liveskillunit.h (under LIVESKILLUNIT_TEST); just
// stub the allocator + the deferred-free lock the index calls around iteration.
#include <stdlib.h>
#define aMalloc(n)     malloc(n)
#define aRealloc(p,n)  realloc(p,n)
#define aFree(p)       free(p)
static int map_freeblock_lock(void)   { return 0; }
static int map_freeblock_unlock(void) { return 0; }
#else
#include "../common/malloc.h"
#include "map.h"            // struct block_list, struct skill_unit
extern int map_freeblock_lock(void);
extern int map_freeblock_unlock(void);
#endif

#include "liveskillunit.h"

#include "livelist.h"

#define LSUIDX(bl) (((struct skill_unit*)(bl))->liveskillunit_idx)

static int* unit_idx(struct block_list* bl) { return &((struct skill_unit*)bl)->liveskillunit_idx; }
static int* unit_in(struct block_list* bl) { return &((struct skill_unit*)bl)->liveskillunit_in; }
static struct livelist units = { NULL, 0, 0, NULL, 0, unit_idx, unit_in };

void liveskillunit_init(void) {}
void liveskillunit_final(void) { livelist_final(&units); }
void liveskillunit_add(struct block_list *bl) { if (bl) livelist_add(&units, bl, bl->m); }
void liveskillunit_remove(struct block_list *bl) { if (bl) livelist_remove(&units, bl); }

void liveskillunit_foreach(int (*func)(struct block_list*, va_list), ...)
{
	int i, n;
	struct block_list **lsu_snap;
	va_list ap;

	if (func == NULL || (n = livelist_snapshot(&units)) == 0)
		return;
	lsu_snap = units.snap;
	va_start(ap, func);

	// Defer skill-unit/group frees triggered by the callback (group->unit is
	// freed via the deferred map_freeblock) so snapshot pointers stay valid.
	map_freeblock_lock();
	for (i = 0; i < n; i++) {
		struct block_list *bl = lsu_snap[i];
		if (LSUIDX(bl) < 0)             // removed from the index during this pass
			continue;
		{ va_list apc; va_copy(apc, ap); func(bl, apc); va_end(apc); }
	}
	map_freeblock_unlock();
	va_end(ap);
}

int liveskillunit_count(int m) { return livelist_count(&units, m); }

void liveskillunit_foreach_map(int m, int (*func)(struct block_list*, va_list), ...)
{
	struct block_list** snap;
	int i, n = livelist_snapshot_map(&units, m, &snap);
	va_list ap;

	if (n == 0)
		return;
	va_start(ap, func);
	map_freeblock_lock();
	for (i = 0; i < n; i++)
		if (LSUIDX(snap[i]) >= 0) { // else removed during this pass
			va_list apc;
			va_copy(apc, ap);
			func(snap[i], apc);
			va_end(apc);
		}
	map_freeblock_unlock();
	va_end(ap);
}
