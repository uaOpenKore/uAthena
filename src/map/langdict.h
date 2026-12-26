// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#ifndef _LANGDICT_H_
#define _LANGDICT_H_

#include <stddef.h>
#include <string.h>

/*==========================================
 * [lang] The dictionaries of all languages (S. 2026-12-26): every English text is held once with a number of its own,
 * a language is one block of translations and, by that number, the place of each in it. Before, every line of every
 * language was two allocations and a tree node: 13 more languages took the map-server 220 MB.
 * Loading: langdict_add() for the lines of one language after another, langdict_seal() after each, langdict_trim() at
 * the end. The strings stay where they are from then on until langdict_free().
 * The includer has aMalloc / aRealloc / aFree (common/malloc.h).
 *------------------------------------------*/
struct langdict_keys {
	char* text;		// the English texts, one after another, each ends with a 0
	unsigned int used, size;
	unsigned int* at;	// [n] where text n starts
	unsigned int* hash;	// [n]
	unsigned int count, max;
	unsigned int* slot;	// open addressing: n + 1, 0 = free
	unsigned int slots;	// a power of 2
};

struct langdict {
	char* text;		// the translations; the first byte is not used
	unsigned int used, size;
	unsigned int* at;	// [n] where the translation of English text n starts, 0 = none
	unsigned int count;	// how many n there are here
};

static unsigned int langdict_hash(const char* s)
{
	unsigned int h = 2166136261u;
	for( ; *s; s++ )
		h = (h ^ (unsigned char)*s) * 16777619u;
	return h;
}

/// The number of an English text, or -1.
static int langdict_find(const struct langdict_keys* k, const char* en)
{
	unsigned int h, i;
	if( k->slots == 0 )
		return -1;
	h = langdict_hash(en);
	for( i = h & (k->slots - 1); k->slot[i] != 0; i = (i + 1) & (k->slots - 1) )
	{
		unsigned int n = k->slot[i] - 1;
		if( k->hash[n] == h && strcmp(k->text + k->at[n], en) == 0 )
			return (int)n;
	}
	return -1;
}

static const char* langdict_key(const struct langdict_keys* k, int n)
{
	return k->text + k->at[n];
}

/// The translation of an English text, or NULL.
static const char* langdict_get(const struct langdict_keys* k, const struct langdict* d, const char* en)
{
	int n;
	if( d->count == 0 || (n = langdict_find(k, en)) < 0 || (unsigned int)n >= d->count || d->at[n] == 0 )
		return NULL;
	return d->text + d->at[n];
}

static void langdict_room(char** text, unsigned int used, unsigned int* size, size_t more)
{
	if( used + more <= *size )
		return;
	while( used + more > *size )
		*size = *size ? *size * 2 : 1024 * 1024;
	*text = *text ? (char*)aRealloc(*text, *size) : (char*)aMalloc(*size);
}

static unsigned int* langdict_numbers(unsigned int* p, unsigned int count)
{
	return p ? (unsigned int*)aRealloc(p, count * sizeof(*p)) : (unsigned int*)aMalloc(count * sizeof(*p));
}

/// Adds a translation, `mark` put before it; returns the English text's number, or -1 if it has one here already
/// (the first one wins).
static int langdict_add(struct langdict_keys* k, struct langdict* d, const char* en, const char* mark, const char* tr)
{
	size_t lm = strlen(mark), lt = strlen(tr) + 1;
	int n = langdict_find(k, en);
	if( n < 0 )
	{
		size_t le = strlen(en) + 1;
		unsigned int i;
		if( k->count == k->max )
		{
			k->max = k->max ? k->max * 2 : 65536;
			k->at = langdict_numbers(k->at, k->max);
			k->hash = langdict_numbers(k->hash, k->max);
		}
		if( (k->count + 1) * 2 > k->slots )
		{	// at most half full
			unsigned int old;
			k->slots = k->slots ? k->slots * 2 : 131072;
			if( k->slot )
				aFree(k->slot);
			k->slot = langdict_numbers(NULL, k->slots);
			memset(k->slot, 0, k->slots * sizeof(*k->slot));
			for( old = 0; old < k->count; old++ )
			{
				for( i = k->hash[old] & (k->slots - 1); k->slot[i] != 0; i = (i + 1) & (k->slots - 1) )
					;
				k->slot[i] = old + 1;
			}
		}
		langdict_room(&k->text, k->used, &k->size, le);
		memcpy(k->text + k->used, en, le);
		n = (int)k->count++;
		k->at[n] = k->used;
		k->used += (unsigned int)le;
		k->hash[n] = langdict_hash(en);
		for( i = k->hash[n] & (k->slots - 1); k->slot[i] != 0; i = (i + 1) & (k->slots - 1) )
			;
		k->slot[i] = (unsigned int)n + 1;
	}
	if( (unsigned int)n >= d->count )
	{
		unsigned int count = d->count ? d->count * 2 : 65536;
		while( (unsigned int)n >= count )
			count *= 2;
		d->at = langdict_numbers(d->at, count);
		memset(d->at + d->count, 0, (count - d->count) * sizeof(*d->at));
		d->count = count;
	}
	if( d->at[n] != 0 )
		return -1;
	if( d->used == 0 )
		d->used = 1;
	langdict_room(&d->text, d->used, &d->size, lm + lt);
	d->at[n] = d->used;
	memcpy(d->text + d->used, mark, lm);
	memcpy(d->text + d->used + lm, tr, lt);
	d->used += (unsigned int)(lm + lt);
	return n;
}

/// `p` cut to what it holds (aRealloc does not make a block smaller).
static void* langdict_cut(void* p, size_t used)
{
	void* q;
	if( p == NULL || used == 0 )
		return p;
	q = aMalloc(used);
	memcpy(q, p, used);
	aFree(p);
	return q;
}

/// A language is read whole: its spare room is given back.
static void langdict_seal(const struct langdict_keys* k, struct langdict* d)
{
	if( d->count > k->count )
		d->count = k->count;
	d->text = (char*)langdict_cut(d->text, d->used);
	d->size = d->used;
	d->at = (unsigned int*)langdict_cut(d->at, d->count * sizeof(*d->at));
}

/// All languages are read.
static void langdict_trim(struct langdict_keys* k)
{
	k->text = (char*)langdict_cut(k->text, k->used);
	k->size = k->used;
	k->at = (unsigned int*)langdict_cut(k->at, k->count * sizeof(*k->at));
	k->hash = (unsigned int*)langdict_cut(k->hash, k->count * sizeof(*k->hash));
	k->max = k->count;
}

static void langdict_free(struct langdict_keys* k, struct langdict* d, int languages)
{
	int l;
	for( l = 0; l < languages; l++ )
	{
		if( d[l].text ) aFree(d[l].text);
		if( d[l].at ) aFree(d[l].at);
		memset(&d[l], 0, sizeof(d[l]));
	}
	if( k->text ) aFree(k->text);
	if( k->at ) aFree(k->at);
	if( k->hash ) aFree(k->hash);
	if( k->slot ) aFree(k->slot);
	memset(k, 0, sizeof(*k));
}

#endif // _LANGDICT_H_
