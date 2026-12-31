// The parts of a map that are joined only by warps, or not at all. (S. 2026-12-31)
// A monster never walks through a warp. When it was reborn anywhere on the map, the monsters killed in one part came
// back in the other one bit by bit and stayed there: abbey01 was half empty after about 950 kills.
#ifndef _MAPPART_H_
#define _MAPPART_H_

#include <stdlib.h>
#include <string.h>

#define MAPPART_MIN_CELLS 20 // smaller parts are holes in the map: nobody can be there
#define MAPPART_HOLE 255     // the number of all of them

static inline int mappart_walkable(const unsigned char* gat, int xs, int ys, int i)
{
	return gat[i] != 1 && gat[i] != 5 && i % xs < xs - 1 && i / xs < ys - 1;
}

/// Numbers the parts of a map: part[x+y*xs] = 0 not walkable, 1..254 a part, MAPPART_HOLE a hole.
/// The last row and the last column are not walkable either, as in map_getcellp.
/// @param gat: cell types of the map, 1 and 5 are not walkable
/// @return how many parts there are without the holes, -1 without memory
static inline int mappart_label(const unsigned char* gat, int xs, int ys, unsigned char* part)
{
	int size = xs * ys, parts = 0, i;
	int* list = (int*)malloc(size * sizeof(int));

	if (list == NULL)
		return -1;
	memset(part, 0, size);
	for (i = 0; i < size; i++) {
		int n = 0, done = 0;
		if (part[i] || !mappart_walkable(gat, xs, ys, i))
			continue;
		part[i] = MAPPART_HOLE;
		list[n++] = i;
		while (done < n) {
			// Four neighbours are enough: a diagonal step needs both straight cells too (path.c, can_move)
			int c = list[done++], x = c % xs, k;
			int next[4] = { x > 0 ? c - 1 : -1, x < xs - 1 ? c + 1 : -1, c - xs, c + xs };
			for (k = 0; k < 4; k++) {
				int o = next[k];
				if (o >= 0 && o < size && !part[o] && mappart_walkable(gat, xs, ys, o)) {
					part[o] = MAPPART_HOLE;
					list[n++] = o;
				}
			}
		}
		if (n >= MAPPART_MIN_CELLS && parts < MAPPART_HOLE - 1) {
			parts++;
			for (done = 0; done < n; done++)
				part[list[done]] = (unsigned char)parts;
		}
	}
	free(list);
	return parts;
}

#endif // _MAPPART_H_
