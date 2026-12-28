// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
//
// [multicore] One flat array of live units per map, shared by livemob.c and liveskillunit.c. A unit keeps its slot
// (idx, -1 = in no list) and its list (m), so taking it out is O(1): the last one moves into the gap. List 0 is for
// units without a map, list m+1 for map m.
#ifndef _LIVELIST_H_
#define _LIVELIST_H_

#include <string.h>

struct livelist_map { struct block_list **arr; int count, cap; struct block_list **snap; int snap_cap; };
struct livelist {
	struct livelist_map *maps; int maps_num;
	int count;                                // units in all lists
	struct block_list **snap; int snap_cap;   // the copy a pass goes over, so that it may add and remove units
	int *(*idx)(struct block_list*);          // the unit's own fields
	int *(*in)(struct block_list*);
};

static void livelist_add(struct livelist* l, struct block_list* bl, int m)
{
	struct livelist_map* q;
	int w = m < 0 ? 0 : m + 1;

	if (w >= l->maps_num) {
		int n = w + 64;
		l->maps = (struct livelist_map*)aRealloc(l->maps, n * sizeof(*l->maps));
		memset(l->maps + l->maps_num, 0, (n - l->maps_num) * sizeof(*l->maps));
		l->maps_num = n;
	}
	q = &l->maps[w];
	if (q->count >= q->cap) {
		q->cap = q->cap ? q->cap * 2 : 16;
		q->arr = (struct block_list**)aRealloc(q->arr, q->cap * sizeof(*q->arr));
	}
	*l->idx(bl) = q->count;
	*l->in(bl) = w;
	q->arr[q->count++] = bl;
	__atomic_add_fetch(&l->count, 1, __ATOMIC_RELAXED);
}

/// Returns 1 when the unit was in a list.
static int livelist_remove(struct livelist* l, struct block_list* bl)
{
	int i = *l->idx(bl), w = *l->in(bl);
	struct livelist_map* q;

	// a never added unit has 0 in its fields (aCalloc): the slot must point back to it
	if (w < 0 || w >= l->maps_num)
		return 0;
	q = &l->maps[w];
	if (i < 0 || i >= q->count || q->arr[i] != bl)
		return 0;
	if (i != --q->count) {
		q->arr[i] = q->arr[q->count];
		*l->idx(q->arr[i]) = i;
	}
	q->arr[q->count] = NULL;
	*l->idx(bl) = -1;
	__atomic_sub_fetch(&l->count, 1, __ATOMIC_RELAXED);
	return 1;
}

/// The unit now stands on map m: a listed one goes over to that map's list.
static inline void livelist_moved(struct livelist* l, struct block_list* bl, int m)
{
	if (*l->idx(bl) >= 0 && *l->in(bl) != (m < 0 ? 0 : m + 1) && livelist_remove(l, bl))
		livelist_add(l, bl, m);
}

/// Copies every listed unit to l->snap and returns how many.
static int livelist_snapshot(struct livelist* l)
{
	int w, n = 0;

	if (l->snap_cap < l->count) {
		l->snap_cap = l->count + l->count / 2 + 64;
		l->snap = (struct block_list**)aRealloc(l->snap, l->snap_cap * sizeof(*l->snap));
	}
	for (w = 0; w < l->maps_num; w++)
		if (l->maps[w].count) {
			memcpy(l->snap + n, l->maps[w].arr, l->maps[w].count * sizeof(*l->snap));
			n += l->maps[w].count;
		}
	return n;
}

/// Copies the units of map m to the list's own snap: every map may go over its units at the same time.
static int livelist_snapshot_map(struct livelist* l, int m, struct block_list*** out)
{
	struct livelist_map* q;

	if (m + 1 >= l->maps_num || (q = &l->maps[m + 1])->count == 0)
		return 0;
	if (q->snap_cap < q->count) {
		q->snap_cap = q->cap;
		q->snap = (struct block_list**)aRealloc(q->snap, q->snap_cap * sizeof(*q->snap));
	}
	memcpy(q->snap, q->arr, q->count * sizeof(*q->snap));
	*out = q->snap;
	return q->count;
}

static inline int livelist_count(struct livelist* l, int m)
{
	return m + 1 < l->maps_num ? l->maps[m + 1].count : 0;
}

static void livelist_final(struct livelist* l)
{
	int w;
	for (w = 0; w < l->maps_num; w++) {
		if (l->maps[w].arr) aFree(l->maps[w].arr);
		if (l->maps[w].snap) aFree(l->maps[w].snap);
	}
	if (l->maps) aFree(l->maps);
	if (l->snap) aFree(l->snap);
	l->maps = NULL; l->snap = NULL;
	l->maps_num = l->count = l->snap_cap = 0;
}

#endif
