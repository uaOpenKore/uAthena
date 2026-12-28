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
#include "../common/core.h" // runflag
#include "../common/socket.h"
#include "clif.h"
#include "mercenary.h"
#include "mercenary_soldier.h"
#include "pc.h"
#include "pet.h"
#include "script.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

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

struct stray { struct block_list* bl; int n; TimerFunc func; };
static struct stray stray;

#ifdef WORLD_CHECK // test builds: goes over every timer of the server
static void world_check(struct block_list* bl)
{
	static int moves, strays;
	int n = world_strays(bl);
	moves++;
	if (n) ShowError("[WORLDCHECK] unit %d on map %d has %d timers elsewhere: %s\n", bl->id, bl->m, n, search_timer_func_list(stray.func));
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
static WORLD_LOCAL struct mail* leaving;
static WORLD_LOCAL int leaving_num, leaving_max;

// The queue of every world. A second core will put a lock around each.
// An entry is a player that comes (f = NULL) or a message for one that should be there.
struct mail { struct map_session_data* sd; WorldMsg f; void* data; int char_id; };
struct inbox { struct mail* v; int num, max; };
static struct inbox* inbox;
static int inbox_waiting; // entries in all queues

// Who is on every map (or loads it), sd->people_pos = the place in the list.
struct people { struct map_session_data** v; int num, max; };
static struct people* people;

static struct mail* pauses; // what waits for the next general pause
static int pauses_num, pauses_max;
static bool in_pause;

static struct { unsigned int arrived, forwarded, settled, sent, resent, lost, paused, stops; int most, pause_ms; } wm; // [WORLDMETRIC]

static void mail_push(struct mail** v, int* num, int* max, struct mail m)
{
	if (*num >= *max) {
		*max = *max ? *max * 2 : 16;
		RECREATE(*v, struct mail, *max);
	}
	(*v)[(*num)++] = m;
}

static void inbox_push(int w, struct mail m)
{
	mail_push(&inbox[w].v, &inbox[w].num, &inbox[w].max, m);
	inbox_waiting++;
}

static struct mail inbox_take(int w, int i)
{
	struct mail m = inbox[w].v[i];
	memmove(inbox[w].v + i, inbox[w].v + i + 1, (inbox[w].num - i - 1) * sizeof(m)); // the order stays
	inbox[w].num--;
	inbox_waiting--;
	return m;
}

static struct mail mail_player(struct map_session_data* sd)
{
	struct mail m = { sd, NULL, NULL, 0 };
	return m;
}

/// Where the player waits in the queue, -1 = not there.
static int inbox_find(int w, struct map_session_data* sd)
{
	int i;
	for (i = 0; i < inbox[w].num && (inbox[w].v[i].f || inbox[w].v[i].sd != sd); i++);
	return i < inbox[w].num ? i : -1;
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

static void people_leave(struct map_session_data* sd)
{
	struct people* p = &people[sd->people_world];
	if (sd->people_pos <= 0)
		return;
	p->v[sd->people_pos - 1] = p->v[--p->num];
	p->v[sd->people_pos - 1]->people_pos = sd->people_pos;
	sd->people_pos = 0;
}

static void people_join(struct map_session_data* sd, int w)
{
	struct people* p = &people[w];
	if (sd->people_pos != 0) // there already, or gone for good (-1)
		return;
	if (p->num >= p->max) {
		p->max = p->max ? p->max * 2 : 16;
		RECREATE(p->v, struct map_session_data*, p->max);
	}
	p->v[p->num++] = sd;
	sd->people_pos = p->num;
	sd->people_world = w;
}

void world_gone(struct map_session_data* sd)
{
	if (people)
		people_leave(sd);
	sd->people_pos = -1;
}

struct map_session_data** world_people(int* num)
{
	*num = people ? people[timer_cur_world].num : 0;
	return people ? people[timer_cur_world].v : NULL;
}

struct map_session_data* world_player(int i, bool client)
{
	struct people* p = &people[timer_cur_world];
	struct map_session_data* sd = i < p->num ? p->v[i] : NULL;

	if (sd == NULL || !sd->state.auth || sd->state.waitingdisconnect)
		return NULL;
	return client && (sd->fd <= 0 || session[sd->fd] == NULL || session[sd->fd]->session_data != sd) ? NULL : sd;
}

int world_people_num(int m)
{
	return people[m + 1].num;
}

void world_each(void (*f)(t_tick tick), int (*num)(int m), t_tick tick)
{
	struct timespec a, b;
	double ms;
	int m, cur = timer_cur_world;

	clock_gettime(CLOCK_MONOTONIC, &a);
	for (m = 0; m < map_num; m++)
		if ((num ? num : world_people_num)(m) > 0) {
			timer_cur_world = m + 1;
			f(tick);
			if (timer_after_hook)
				timer_after_hook();
			world_packet_over();
		}
	timer_cur_world = cur;
	clock_gettime(CLOCK_MONOTONIC, &b);
	ms = (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6;
	if (metrics_log) { // the time of the maps, though a timer of the server calls it
		timer_metric_world_ms[0] -= ms;
		timer_metric_world_ms[1] += ms;
	}
}

/// The old world packs the player and puts it into the queue of the new one: its last touch.
static void world_hand_over(struct map_session_data* sd)
{
	int i, to = sd->bl.m + 1;

	if (sd->world == to) { // sent away and called back by the same script
		sd->transit = WT_HOME;
		return;
	}
	people_leave(sd);
	sd->carried = timer_take(sd->world, &sd->carried_num, timer_of_player, sd);
	for (i = 0; i < sd->carried_num; i++)
		if (is_sleeper(get_timer(sd->carried[i])))
			script_sleeper_leave((struct script_state*)get_timer(sd->carried[i])->data);
	sd->transit = WT_QUEUED;
	sd->world = to;
	inbox_push(to, mail_player(sd));
}

static void world_after(void)
{
	int i;
	timer_after_hook = NULL;
	for (i = 0; i < leaving_num; i++)
		world_hand_over(leaving[i].sd);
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
	people_join(sd, w);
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

/// A message at the head of the queue of world w: runs, or goes after its player.
static void world_message(int w, struct mail m)
{
	struct map_session_data* sd = m.char_id ? map_charid2sd(m.char_id) : NULL;
	int cur = timer_cur_world;

	if (sd && (sd->world != w || sd->transit != WT_HOME)) {
		wm.resent++;
		inbox_push(sd->world, m);
		return;
	}
	if (sd == NULL && m.char_id)
		wm.lost++;
	timer_cur_world = w;
	m.f(sd, m.data);
	timer_cur_world = cur;
	if (m.data)
		aFree(m.data);
}

void world_send(struct map_session_data* to, WorldMsg f, void* data)
{
	struct mail m = { NULL, f, data, to->status.char_id };

	if (inbox == NULL || in_pause || (to->world == timer_cur_world && to->transit != WT_QUEUED)) {
		f(to, data);
		if (data)
			aFree(data);
		return;
	}
	wm.sent++;
	inbox_push(to->world, m);
}

void world_send_char(int char_id, WorldMsg f, void* data)
{
	struct map_session_data* sd = map_charid2sd(char_id);
	if (sd) {
		world_send(sd, f, data);
		return;
	}
	f(NULL, data);
	if (data)
		aFree(data);
}

static void send_world(int w, WorldMsg f, const void* data, size_t len)
{
	struct mail m = { NULL, f, NULL, 0 };
	int cur = timer_cur_world;

	if (people == NULL || people[w].num == 0)
		return;
	m.data = aMalloc(len);
	memcpy(m.data, data, len);
	if (in_pause || w == cur || !runflag) {
		timer_cur_world = w;
		f(NULL, m.data);
		timer_cur_world = cur;
		aFree(m.data);
		return;
	}
	wm.sent++;
	inbox_push(w, m);
}

void world_send_map(int m, WorldMsg f, const void* data, size_t len)
{
	send_world(m + 1, f, data, len);
}

void world_send_all(WorldMsg f, const void* data, size_t len)
{
	int w;
	for (w = 1; w <= map_num; w++)
		send_world(w, f, data, len);
}

void world_pause(struct map_session_data* sd, WorldMsg f, void* data)
{
	struct mail m = { NULL, f, data, sd ? sd->status.char_id : 0 };
	mail_push(&pauses, &pauses_num, &pauses_max, m);
}

bool world_all_mine(void)
{
	return in_pause || timer_cur_world == 0;
}

bool world_in_pause(void)
{
	return in_pause;
}

static void world_run_pause(void)
{
	t_tick t0 = gettick_nocache();
	int i, n = pauses_num, ms; // what a command asks for in the pause waits for the next one

	world_settle();
	in_pause = true;
	timer_cur_world = 0;
	for (i = 0; i < n; i++) {
		struct mail m = pauses[i]; // the list may grow and move
		m.f(m.char_id ? map_charid2sd(m.char_id) : NULL, m.data);
		if (m.data)
			aFree(m.data);
		world_settle(); // the next one finds everybody at home again
	}
	in_pause = false;
	memmove(pauses, pauses + n, (pauses_num - n) * sizeof(*pauses));
	pauses_num -= n;
	wm.paused += n;
	ms = (int)DIFF_TICK(gettick_nocache(), t0);
	if (ms > wm.pause_ms)
		wm.pause_ms = ms;
}

/// Before every round of the timers: the pause if somebody wants one, then the queues of the maps, players and
/// messages in the order they came. True = something was done.
static bool world_round(void)
{
	bool did = false;
	int w;

	if (leaving_num)
		world_after(); // sent away outside of a timer and of a packet (the server itself: login, party recall)
	if (pauses_num) {
		world_run_pause();
		did = true;
	}
	if (inbox_waiting == 0)
		return did;
	if (inbox_waiting > wm.most)
		wm.most = inbox_waiting;
#ifdef WORLD_CHECK // one core empties the queues before anything else can happen to a player in them: make it happen
	if (rnd()%4 == 0) {
		int k = rnd()%3, i, to;
		for (w = 0; w <= map_num && inbox[w].num == 0; w++);
		if (w <= map_num) {
			struct map_session_data* sd = inbox[w].v[rnd()%inbox[w].num].sd;
			if (sd == NULL) // a message
				;
			else if (k == 0) { // another map sends it on
				for (i = 0; i < 100 && (map[to = rnd()%map_num].m < 0 || to == sd->bl.m); i++);
				if (i < 100)
					pc_setpos(sd, map[to].index, 0, 0, 3);
			} else if (k == 1) // a timer of it is set anew on the way
				for (i = 0; i < sd->carried_num; i++) {
					struct TimerData* td = get_timer(sd->carried[i]);
					if (td->func)
						settick_timer(sd->carried[i], td->tick + 1);
				}
			else
				world_settle_sd(sd);
		}
	}
#endif
	for (w = 0; w <= map_num && inbox_waiting; w++) {
		int n = inbox[w].num; // what comes meanwhile waits for the next round
		while (n-- > 0 && inbox[w].num) {
			struct mail m = inbox_take(w, 0);
			if (m.f)
				world_message(w, m);
			else if (m.sd->bl.m + 1 != w) { // another map (a GM, a party call) sent it on while it waited
				wm.forwarded++;
				m.sd->world = m.sd->bl.m + 1;
				inbox_push(m.sd->world, m);
			} else
				world_arrive(m.sd);
		}
	}
	return true;
}

void world_leave(struct map_session_data* sd)
{
	if (inbox == NULL || sd->transit != WT_HOME || sd->world == sd->bl.m + 1)
		return; // on its way already: it ends where bl.m says
	sd->transit = WT_LEAVING;
	mail_push(&leaving, &leaving_num, &leaving_max, mail_player(sd));
	timer_after_hook = world_after;
}

void world_settle_sd(struct map_session_data* sd)
{
	if (sd->transit == WT_HOME)
		return;
	wm.settled++;
	if (sd->transit == WT_LEAVING) {
		int i;
		for (i = 0; i < leaving_num && leaving[i].sd != sd; i++);
		if (i < leaving_num)
			memmove(leaving + i, leaving + i + 1, (--leaving_num - i) * sizeof(*leaving));
		world_hand_over(sd);
	}
	if (sd->transit == WT_QUEUED) {
		int i = inbox_find(sd->world, sd);
		if (i >= 0)
			inbox_take(sd->world, i);
		sd->world = sd->bl.m + 1;
		world_arrive(sd);
	}
}

void world_settle(void)
{
	int w;
	while (leaving_num)
		world_settle_sd(leaving[0].sd);
	for (w = 0; w <= map_num && inbox_waiting; w++) {
		int i = 0;
		while (i < inbox[w].num) // the messages stay
			if (inbox[w].v[i].f)
				i++;
			else {
				world_settle_sd(inbox[w].v[i].sd);
				i = 0;
			}
	}
}

static void stray_count(int tid, struct TimerData* td, void* arg)
{
	if (td->func && td->id == stray.bl->id && td->world != world_of(stray.bl) && timer_kind_of(td->func) == K_UNIT) {
		stray.n++;
		stray.func = td->func;
	}
}

int world_strays(struct block_list* bl)
{
	stray.bl = bl;
	stray.n = 0;
	stray.func = NULL;
	timer_foreach_any(stray_count, NULL);
	return stray.n;
}

/*==========================================
 * [WORLDMETRIC] where code of one map reaches into another
 *------------------------------------------*/
#define TOUCH_MAX 512
static struct touch { const char *who, *what; TimerFunc in; unsigned int n; } touches[TOUCH_MAX];
static unsigned int touch_lost;
static WORLD_LOCAL unsigned int touch_run; // timer_metric_run at the last one
static WORLD_LOCAL TimerFunc touch_func;

void world_packet_over(void)
{
	touch_run = timer_metric_run - 1;
}

void world_touch(int m, const char* who, const char* what)
{
	unsigned int i, n;

	if (timer_cur_world == 0 || in_pause || m < 0 || m + 1 == timer_cur_world)
		return;
	if (touch_run != timer_metric_run || touch_func != timer_cur_func) { // the first one of this callback or packet
		touch_run = timer_metric_run;
		touch_func = timer_cur_func;
		wm.stops++;
	}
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

void world_npc_touch(int m, const char* who)
{
	world_touch(m, who, "npc_name2id");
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
	ShowInfo("[WORLDMETRIC] messages between maps: %u, sent after a player %u, player gone %u; done in a general pause: %u, the longest %d ms\n",
		wm.sent, wm.resent, wm.lost, wm.paused, wm.pause_ms);
	ShowInfo("[WORLDMETRIC] callbacks and packets of a map that reached into others: %u; timers of the server itself took %.0f ms, those of the maps %.0f ms\n",
		wm.stops, timer_metric_world_ms[0], timer_metric_world_ms[1]);
	timer_metric_world_ms[0] = timer_metric_world_ms[1] = 0;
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
	CREATE(people, struct people, map_num + 1);
	timer_round_hook = world_round;
	add_timer_func_list(world_metric_timer, "world_metric_timer");
	add_timer_interval(gettick() + METRIC_MS, world_metric_timer, 0, 0, METRIC_MS);
}

void world_final(void)
{
	int w, i;
	world_metric();
	timer_world_hook = NULL;
	timer_round_hook = NULL;
	timer_after_hook = NULL;
	for (w = 0; w <= map_num && inbox; w++)
		if (inbox[w].v) {
			for (i = 0; i < inbox[w].num; i++)
				if (inbox[w].v[i].data)
					aFree(inbox[w].v[i].data);
			aFree(inbox[w].v);
		}
	if (inbox) aFree(inbox);
	for (w = 0; w <= map_num && people; w++)
		if (people[w].v)
			aFree(people[w].v);
	if (people) aFree(people);
	people = NULL;
	if (leaving) aFree(leaving);
	for (i = 0; i < pauses_num; i++)
		if (pauses[i].data)
			aFree(pauses[i].data);
	if (pauses) aFree(pauses);
	pauses = NULL;
	pauses_num = pauses_max = 0;
	inbox = NULL;
	leaving = NULL;
	leaving_num = leaving_max = inbox_waiting = 0;
}
