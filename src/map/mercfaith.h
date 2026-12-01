// Copyright (c) uAthena / bornrok.com
// Mercenary loyalty from kills (S. 2026-12-01): a kill is worth <mercenary level> x <multiplier> points, where the
// multiplier follows the level gap -- a monster 0..9 levels below the mercenary gives 10..1, 10+ below gives 0, a
// stronger one 10 x 1.15^gap up to 100, a boss twice that; every 660 x <mercenary level> points (66 kills of
// monsters of the mercenary's own level) is +1 loyalty. Pure rules only, so test_mercfaith.c needs nothing else;
// mercenary_soldier.c keeps the points per guild in the owner's MERC_PTS_* variables.
#ifndef _MERCFAITH_H_
#define _MERCFAITH_H_

// Points a kill is worth.
static inline int mercfaith_points(int merc_lv, int mob_lv, int boss)
{
	int gap = mob_lv - merc_lv, mult10; // multiplier x10
	if (merc_lv <= 0 || gap <= -10)
		return 0;
	if (gap <= 0)
		mult10 = (10 + gap) * 10;
	else {
		double m = 100.0;
		int i;
		for (i = 0; i < gap && m < 1000.0; i++)
			m *= 1.15;
		mult10 = m > 1000.0 ? 1000 : (int)(m + 0.5);
	}
	if (boss)
		mult10 *= 2;
	return merc_lv * mult10 / 10;
}

// Points per +1 loyalty.
static inline int mercfaith_threshold(int merc_lv)
{
	return 660 * (merc_lv > 0 ? merc_lv : 1);
}

#endif /* _MERCFAITH_H_ */
