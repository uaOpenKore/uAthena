// gcc -o /tmp/test_mercfaith src/map/test_mercfaith.c && /tmp/test_mercfaith
#include <stdio.h>
#include "mercfaith.h"
static int fails = 0;
#define EQ(a,b,what) do { int _a=(a), _b=(b); if (_a!=_b) { printf("FAIL %s: %d != %d\n", what, _a, _b); fails++; } else printf("ok   %s = %d\n", what, _a); } while (0)
int main(void)
{
	EQ(mercfaith_points(20, 20, 0), 200, "lv20 merc, lv20 mob: x10");
	EQ(mercfaith_points(20, 19, 0), 180, "1 level below: x9");
	EQ(mercfaith_points(20, 11, 0), 20, "9 below: x1");
	EQ(mercfaith_points(20, 10, 0), 0, "10 below: nothing");
	EQ(mercfaith_points(20, 1, 0), 0, "far below: nothing");
	EQ(mercfaith_points(20, 25, 0), 402, "5 above: x20.1");
	EQ(mercfaith_points(20, 30, 0), 810, "10 above: x40.5");
	EQ(mercfaith_points(20, 37, 0), 2000, "17 above: x100 cap");
	EQ(mercfaith_points(20, 90, 0), 2000, "far above: still x100");
	EQ(mercfaith_points(20, 20, 1), 400, "a boss of its level: x2");
	EQ(mercfaith_points(20, 90, 1), 4000, "a strong boss: x100 x2");
	EQ(mercfaith_threshold(20), 13200, "lv20: 66 equal kills per +1");
	EQ(mercfaith_threshold(20) / mercfaith_points(20, 20, 0), 66, "66 kills");
	EQ(mercfaith_threshold(95) / mercfaith_points(95, 95, 0), 66, "lv95: 66 kills too");
	printf(fails ? "FAILED\n" : "ALL PASSED\n");
	return fails != 0;
}
