// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
//
// See world.h. [multicore]

#include "../common/cbasetypes.h"
#include "../common/timer.h"
#include "../common/showmsg.h"
#include "../common/malloc.h"

#define WORLD_C // no counting wrappers in here (map.h)
#include "map.h"
#include "world.h"

#include <stdlib.h>
#include <string.h>

#define METRIC_MS 3600000 // the summary of the foreign accesses, once an hour

// What the id of a timer means, by the function it calls.
enum timer_kind { K_CURRENT, K_UNIT, K_MAP, K_SERVER };

static const struct { const char* name; enum timer_kind kind; } kind_names[] = {
	// id = a unit: the timer lives where the unit is
	{ "battle_delay_damage_sub", K_UNIT }, { "clif_delayquit", K_UNIT }, { "clif_initstatus_deferred_timeout", K_UNIT },
	{ "kaahi_heal_timer", K_UNIT }, { "map_clearflooritem_timer", K_UNIT }, { "merc_hom_hungry", K_UNIT },
	{ "merc_contract_end", K_UNIT }, { "mob_delayspawn", K_UNIT }, { "mob_respawn", K_UNIT },
	{ "mob_spawn_guardian_sub", K_UNIT }, { "mob_timer_delete", K_UNIT }, { "npc_event_timer", K_UNIT },
	{ "npc_timerevent", K_UNIT }, { "pc_calc_pvprank_timer", K_UNIT }, { "pc_endautobonus", K_UNIT },
	{ "pc_eventtimer", K_UNIT }, { "pc_follow_timer", K_UNIT }, { "pc_inventory_rental_end", K_UNIT },
	{ "pc_invincible_timer", K_UNIT }, { "pc_online_reward_timer", K_UNIT }, { "pc_playlimit_kick", K_UNIT },
	{ "pc_respawn", K_UNIT }, { "pc_spiritball_timer", K_UNIT }, { "pet_heal_timer", K_UNIT }, { "pet_hungry", K_UNIT },
	{ "pet_recovery_timer", K_UNIT }, { "pet_skill_bonus_timer", K_UNIT }, { "pet_skill_support_timer", K_UNIT },
	{ "skill_blockmerc_end", K_UNIT }, { "skill_blockpc_end", K_UNIT }, { "skill_castend_id", K_UNIT },
	{ "skill_castend_pos", K_UNIT }, { "skill_timerskill", K_UNIT }, { "status_calc_pc_timer_cb", K_UNIT },
	{ "status_change_timer", K_UNIT }, { "unit_attack_timer", K_UNIT }, { "unit_delay_walktoxy_timer", K_UNIT },
	{ "unit_walktobl_sub", K_UNIT }, { "unit_walktoxy_timer", K_UNIT },
	// id = a map
	{ "guild_gvg_eliminate_timer", K_MAP }, { "map_removemobs_timer", K_MAP },
	// id = nothing useful (a pointer, a character): the world whose code adds it
	{ "clif_clearunit_delayed_sub", K_CURRENT }, { "mob_delay_item_drop", K_CURRENT }, { "pet_delay_item_drop", K_CURRENT },
	{ "run_script_timer", K_CURRENT },
	// all others: the server itself
};

// function -> kind, open addressing
#define KIND_SLOTS 512
static struct { TimerFunc func; enum timer_kind kind; } kinds[KIND_SLOTS];

static enum timer_kind timer_kind_of(TimerFunc func)
{
	unsigned int i = (unsigned int)(((uintptr_t)func >> 4) * 2654435761u) % KIND_SLOTS, k, n = 0;

	while (kinds[i].func != func) {
		if (kinds[i].func == NULL) {
			const char* name = search_timer_func_list(func);
			kinds[i].kind = K_SERVER;
			for (k = 0; k < ARRAYLENGTH(kind_names); k++)
				if (strcmp(kind_names[k].name, name) == 0)
					kinds[i].kind = kind_names[k].kind;
			if (strcmp(name, "unknown timer function") == 0)
				ShowWarning("[WORLDMETRIC] timer function %p has no name (add_timer_func_list), its timers run in world 0.\n", (void*)func);
			kinds[i].func = func;
			break;
		}
		if (++n >= KIND_SLOTS)
			return K_SERVER; // more timer functions than slots: cannot happen, there are about 70
		i = (i + 1) % KIND_SLOTS;
	}
	return kinds[i].kind;
}

static int world_of_timer(TimerFunc func, intptr_t id)
{
	struct block_list* bl;

	switch (timer_kind_of(func)) {
	case K_UNIT:
		if ((bl = map_id2bl((int)id)) == NULL)
			return timer_cur_world; // not registered yet, or already gone
		if (timer_cur_world && bl->m + 1 != timer_cur_world)
			world_touch(bl->m, search_timer_func_list(func), "add_timer");
		return bl->m < 0 ? 0 : bl->m + 1;
	case K_MAP:
		return (int)id + 1;
	case K_CURRENT:
		return timer_cur_world;
	default:
		return 0;
	}
}

static bool timer_of_unit(struct TimerData* td, void* arg)
{
	return td->id == (intptr_t)arg && timer_kind_of(td->func) == K_UNIT;
}

void world_unit_moved(struct block_list* bl, int old_m)
{
	if (bl != NULL && old_m != bl->m)
		timer_move(old_m < 0 ? 0 : old_m + 1, bl->m < 0 ? 0 : bl->m + 1, timer_of_unit, (void*)(intptr_t)bl->id);
#ifdef WORLD_CHECK // test builds: goes over every timer of the server
	if (bl != NULL) {
		static int moves, strays;
		int n = world_strays(bl);
		moves++;
		if (n) ShowError("world_unit_moved: unit %d on map %d has %d timers elsewhere\n", bl->id, bl->m, n);
		if (n) strays++;
		if (moves % 50 == 0) ShowInfo("[WORLDCHECK] %d moves, %d with a timer left behind\n", moves, strays);
	}
#endif
}

struct stray { struct block_list* bl; int n; };
static struct stray stray;
static void stray_count(int tid, struct TimerData* td, void* arg)
{
	if (td->func && td->id == stray.bl->id && td->world != stray.bl->m + 1 && timer_kind_of(td->func) == K_UNIT)
		stray.n++;
}

int world_strays(struct block_list* bl)
{
	stray.bl = bl;
	stray.n = 0;
	timer_foreach_any(stray_count, NULL);
	return stray.n;
}

/*==========================================
 * [WORLDMETRIC] where code of one map reaches into another
 *------------------------------------------*/
#define TOUCH_MAX 512
static struct touch { const char *who, *what; TimerFunc in; unsigned int n; } touches[TOUCH_MAX];
static unsigned int touch_lost;

void world_touch(int m, const char* who, const char* what)
{
	unsigned int i, n;

	if (timer_cur_world == 0 || m < 0 || m + 1 == timer_cur_world)
		return;
	i = (unsigned int)(((uintptr_t)who ^ ((uintptr_t)what << 3) ^ (uintptr_t)timer_cur_func) * 2654435761u >> 7) % TOUCH_MAX;
	for (n = 0; n < TOUCH_MAX; n++, i = (i + 1) % TOUCH_MAX) {
		if (touches[i].who == NULL) {
			touches[i].who = who;
			touches[i].what = what;
			touches[i].in = timer_cur_func;
		}
		if (touches[i].who == who && touches[i].what == what && touches[i].in == timer_cur_func) {
			touches[i].n++;
			return;
		}
	}
	touch_lost++;
}

static int touch_cmp(const void* a, const void* b)
{
	unsigned int x = ((const struct touch*)a)->n, y = ((const struct touch*)b)->n;
	return x < y ? 1 : x > y ? -1 : 0;
}

static void world_metric(void)
{
	static struct touch t[TOUCH_MAX];
	int i;

	if (!metrics_log)
		return;
	memcpy(t, touches, sizeof(t));
	memset(touches, 0, sizeof(touches));
	qsort(t, TOUCH_MAX, sizeof(t[0]), touch_cmp);
	for (i = 0; i < TOUCH_MAX && t[i].n; i++)
		ShowInfo("[WORLDMETRIC] other map: %s > %s x%u in %s\n", t[i].who, t[i].what, t[i].n,
			t[i].in ? search_timer_func_list(t[i].in) : "a packet");
	if (touch_lost)
		ShowInfo("[WORLDMETRIC] and x%u in places the table had no room for\n", touch_lost);
	touch_lost = 0;
}

static int world_metric_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	world_metric();
	return 0;
}

void world_init(void)
{
	timer_set_worlds(map_num + 1);
	timer_world_hook = world_of_timer;
	add_timer_func_list(world_metric_timer, "world_metric_timer");
	add_timer_interval(gettick() + METRIC_MS, world_metric_timer, 0, 0, METRIC_MS);
}

void world_final(void)
{
	world_metric();
	timer_world_hook = NULL;
}
