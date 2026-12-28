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
#include "../common/socket.h"
#include "clif.h"
#include "mercenary.h"
#include "mercenary_soldier.h"
#include "pc.h"
#include "pet.h"
#include "script.h"

#include <stdlib.h>
#include <string.h>

#define METRIC_MS 3600000 // the summary of the foreign accesses, once an hour

// What the id of a timer means, by the function it calls.
enum timer_kind { K_CURRENT, K_UNIT, K_CHAR, K_MAP, K_SERVER };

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
	// id = a character (0 = none: the current world)
	{ "run_script_timer", K_CHAR },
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

int world_of(struct block_list* bl)
{
	struct map_session_data* sd = NULL;

	switch (bl->type) {
	case BL_PC:  sd = (TBL_PC*)bl; break;
	case BL_PET: sd = ((TBL_PET*)bl)->msd; break;
	case BL_HOM: sd = ((TBL_HOM*)bl)->master; break;
	case BL_MER: sd = ((TBL_MER*)bl)->master; break;
	default: break;
	}
	return sd ? sd->world : bl->m < 0 ? 0 : bl->m + 1;
}

static int world_of_timer(TimerFunc func, intptr_t id)
{
	struct map_session_data* sd;
	struct block_list* bl;

	switch (timer_kind_of(func)) {
	case K_UNIT:
		if ((bl = map_id2bl((int)id)) == NULL)
			return timer_cur_world; // not registered yet, or already gone
		if (timer_cur_world && world_of(bl) != timer_cur_world)
			world_touch(world_of(bl) - 1, search_timer_func_list(func), "add_timer");
		return world_of(bl);
	case K_CHAR:
		return id && (sd = map_charid2sd((int)id)) != NULL ? sd->world : timer_cur_world;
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

#ifdef WORLD_CHECK // test builds: goes over every timer of the server
static void world_check(struct block_list* bl)
{
	static int moves, strays;
	int n = world_strays(bl);
	moves++;
	if (n) ShowError("[WORLDCHECK] unit %d on map %d has %d timers elsewhere\n", bl->id, bl->m, n);
	if (n) strays++;
	if (moves % 50 == 0) ShowInfo("[WORLDCHECK] %d moves, %d with a timer left behind\n", moves, strays);
}
#else
#define world_check(bl) ((void)0)
#endif

void world_unit_moved(struct block_list* bl, int old_m)
{
	if (bl != NULL && old_m != bl->m) {
		timer_move(old_m < 0 ? 0 : old_m + 1, bl->m < 0 ? 0 : bl->m + 1, timer_of_unit, (void*)(intptr_t)bl->id);
		world_check(bl);
	}
}

/*==========================================
 * A player between two maps (world.h)
 *------------------------------------------*/
// Players the world that runs now has sent away, until its callback is over.
static struct map_session_data** leaving;
static int leaving_num, leaving_max;

// The queue of every world. A second core will put a lock around each.
struct inbox { struct map_session_data** sd; int num, max; };
static struct inbox* inbox;
static int inbox_waiting; // players in all queues

static struct { unsigned int arrived, forwarded, settled; int most; } wm; // [WORLDMETRIC]

static void sd_push(struct map_session_data*** v, int* num, int* max, struct map_session_data* sd)
{
	if (*num >= *max) {
		*max = *max ? *max * 2 : 16;
		RECREATE(*v, struct map_session_data*, *max);
	}
	(*v)[(*num)++] = sd;
}

static bool sd_remove(struct map_session_data** v, int* num, struct map_session_data* sd)
{
	int i;
	for (i = 0; i < *num; i++)
		if (v[i] == sd) {
			memmove(v + i, v + i + 1, (*num - i - 1) * sizeof(*v)); // the order stays
			(*num)--;
			return true;
		}
	return false;
}

static bool timer_of_player(struct TimerData* td, void* arg)
{
	struct map_session_data* sd = (struct map_session_data*)arg;

	switch (timer_kind_of(td->func)) {
	case K_UNIT:
		return td->id == sd->bl.id || (sd->pd && td->id == sd->pd->bl.id) || (sd->hd && td->id == sd->hd->bl.id)
			|| (sd->md && td->id == sd->md->bl.id);
	case K_CHAR:
		return td->id != 0 && td->id == sd->status.char_id;
	default:
		return false;
	}
}

static bool is_sleeper(const struct TimerData* td)
{
	return td->func == run_script_timer;
}

/// The old world packs the player and puts it into the queue of the new one: its last touch.
static void world_hand_over(struct map_session_data* sd)
{
	int i, to = sd->bl.m + 1;

	if (sd->world == to) { // sent away and called back by the same script
		sd->transit = WT_HOME;
		return;
	}
	sd->carried = timer_take(sd->world, &sd->carried_num, timer_of_player, sd);
	for (i = 0; i < sd->carried_num; i++)
		if (is_sleeper(get_timer(sd->carried[i])))
			script_sleeper_leave((struct script_state*)get_timer(sd->carried[i])->data);
	sd->transit = WT_QUEUED;
	sd->world = to;
	sd_push(&inbox[to].sd, &inbox[to].num, &inbox[to].max, sd);
	inbox_waiting++;
}

static void world_after(void)
{
	int i;
	timer_after_hook = NULL;
	for (i = 0; i < leaving_num; i++)
		world_hand_over(leaving[i]);
	leaving_num = 0;
}

/// The new world takes the player: timers and sleepers first, then what came for it on the way.
static void world_arrive(struct map_session_data* sd)
{
	int i, w = sd->world, cur = timer_cur_world;

	timer_cur_world = w;
	timer_give(w, sd->carried, sd->carried_num);
	for (i = 0; i < sd->carried_num; i++) {
		struct TimerData* td = get_timer(sd->carried[i]);
		if (is_sleeper(td)) // one stopped on the way has no function any more
			script_sleeper_arrive((struct script_state*)td->data, w);
	}
	if (sd->carried)
		aFree(sd->carried);
	sd->carried = NULL;
	sd->carried_num = 0;
	sd->transit = WT_HOME;
	wm.arrived++;
	world_check(&sd->bl);
	if (sd->pd) world_check(&sd->pd->bl);
	if (sd->hd) world_check(&sd->hd->bl);
	if (sd->md) world_check(&sd->md->bl);
	if (sd->load_on_arrival) {
		sd->load_on_arrival = false;
		clif_parse_LoadEndAck(sd->fd, sd);
	}
	if (sd->fd > 0 && session[sd->fd])
		socket_parse_mark(sd->fd); // packets that waited, or a closed connection
	timer_cur_world = cur;
}

/// Before every round of the timers: the players in the queues get to their maps. True = somebody did.
static bool world_round(void)
{
	int w;

	if (leaving_num)
		world_after(); // sent away outside of a timer and of a packet (the server itself: login, party recall)
	if (inbox_waiting == 0)
		return false;
#ifdef WORLD_CHECK // one core empties the queues before anything else can happen to a player in them: make it happen
	if (rnd()%4 == 0) {
		int k = rnd()%3, i, to;
		for (w = 0; w <= map_num && inbox[w].num == 0; w++);
		if (w <= map_num) {
			struct map_session_data* sd = inbox[w].sd[rnd()%inbox[w].num];
			if (k == 0) { // another map sends it on
				for (i = 0; i < 100 && (map[to = rnd()%map_num].m < 0 || to == sd->bl.m); i++);
				if (i < 100)
					pc_setpos(sd, map[to].index, 0, 0, 3);
			} else if (k == 1) // a timer of it is deleted and another set anew on the way
				for (i = 0; i < sd->carried_num; i++) {
					struct TimerData* td = get_timer(sd->carried[i]);
					if (td->func)
						settick_timer(sd->carried[i], td->tick + 1);
				}
			else
				world_settle_sd(sd);
			if (inbox_waiting == 0)
				return true;
		}
	}
#endif
	if (inbox_waiting > wm.most)
		wm.most = inbox_waiting;
	for (w = 0; w <= map_num && inbox_waiting; w++)
		while (inbox[w].num) {
			struct map_session_data* sd = inbox[w].sd[0];
			sd_remove(inbox[w].sd, &inbox[w].num, sd);
			inbox_waiting--;
			if (sd->bl.m + 1 != w) { // another map (a GM, a party call) sent it on while it waited
				wm.forwarded++;
				sd->world = sd->bl.m + 1;
				sd_push(&inbox[sd->world].sd, &inbox[sd->world].num, &inbox[sd->world].max, sd);
				inbox_waiting++;
				if (sd->world < w)
					w = -1; // its queue was passed already
				if (w < 0)
					break;
				continue;
			}
			world_arrive(sd);
		}
	return true;
}

void world_leave(struct map_session_data* sd)
{
	if (inbox == NULL || sd->transit != WT_HOME || sd->world == sd->bl.m + 1)
		return; // on its way already: it ends where bl.m says
	sd->transit = WT_LEAVING;
	sd_push(&leaving, &leaving_num, &leaving_max, sd);
	timer_after_hook = world_after;
}

void world_settle_sd(struct map_session_data* sd)
{
	if (sd->transit == WT_HOME)
		return;
	wm.settled++;
	if (sd->transit == WT_LEAVING) {
		sd_remove(leaving, &leaving_num, sd);
		world_hand_over(sd);
	}
	if (sd->transit == WT_QUEUED) {
		sd_remove(inbox[sd->world].sd, &inbox[sd->world].num, sd);
		inbox_waiting--;
		sd->world = sd->bl.m + 1;
		world_arrive(sd);
	}
}

void world_settle(void)
{
	int w;
	while (leaving_num)
		world_settle_sd(leaving[0]);
	for (w = 0; w <= map_num && inbox; w++)
		while (inbox[w].num)
			world_settle_sd(inbox[w].sd[0]);
}

struct stray { struct block_list* bl; int n; };
static struct stray stray;
static void stray_count(int tid, struct TimerData* td, void* arg)
{
	if (td->func && td->id == stray.bl->id && td->world != world_of(stray.bl) && timer_kind_of(td->func) == K_UNIT)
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
	ShowInfo("[WORLDMETRIC] players that changed maps: %u, sent on while waiting %u, settled by a logout or a reload %u, most waiting at once %d\n",
		wm.arrived, wm.forwarded, wm.settled, wm.most);
	memset(&wm, 0, sizeof(wm));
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
	CREATE(inbox, struct inbox, map_num + 1);
	timer_round_hook = world_round;
	add_timer_func_list(world_metric_timer, "world_metric_timer");
	add_timer_interval(gettick() + METRIC_MS, world_metric_timer, 0, 0, METRIC_MS);
}

void world_final(void)
{
	int w;
	world_metric();
	timer_world_hook = NULL;
	timer_round_hook = NULL;
	timer_after_hook = NULL;
	for (w = 0; w <= map_num && inbox; w++)
		if (inbox[w].sd)
			aFree(inbox[w].sd);
	if (inbox) aFree(inbox);
	if (leaving) aFree(leaving);
	inbox = NULL;
	leaving = NULL;
	leaving_num = leaving_max = inbox_waiting = 0;
}
