// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
//
// See world.h. [multicore]

#include "../common/cbasetypes.h"
#include "../common/timer.h"
#include "../common/cores.h"
#include "../common/showmsg.h"
#include "../common/malloc.h"

#define WORLD_C // no counting wrappers in here (map.h)
#include "map.h"
#include "world.h"
#include "../common/core.h" // runflag
#include "../common/socket.h"
#include "clif.h"
#include "chrif.h"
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

static pthread_mutex_t kinds_lock = PTHREAD_MUTEX_INITIALIZER;

static enum timer_kind timer_kind_of(TimerFunc func)
{
	unsigned int first = (unsigned int)(((uintptr_t)func >> 4) * 2654435761u) % KIND_SLOTS, i, k, n;
	enum timer_kind kind = K_SERVER;
	TimerFunc f;

	// a slot is filled once: the kind first, then the function
	for (i = first, n = 0; n < KIND_SLOTS && (f = __atomic_load_n(&kinds[i].func, __ATOMIC_ACQUIRE)) != NULL; n++, i = (i + 1) % KIND_SLOTS)
		if (f == func)
			return kinds[i].kind;

	CORES_LOCK(&kinds_lock);
	for (i = first, n = 0; n < KIND_SLOTS && kinds[i].func != NULL && kinds[i].func != func; n++)
		i = (i + 1) % KIND_SLOTS;
	if (n < KIND_SLOTS && kinds[i].func == func)
		kind = kinds[i].kind; // another core was faster
	else if (n < KIND_SLOTS) { // there are about 70 timer functions, so there is always room
		const char* name = search_timer_func_list(func);
		for (k = 0; k < ARRAYLENGTH(kind_names); k++)
			if (strcmp(kind_names[k].name, name) == 0)
				kind = kind_names[k].kind;
		if (strcmp(name, "unknown timer function") == 0)
			ShowWarning("[WORLDMETRIC] timer function %p has no name (add_timer_func_list), its timers run in world 0.\n", (void*)func);
		kinds[i].kind = kind;
		__atomic_store_n(&kinds[i].func, func, __ATOMIC_RELEASE);
	}
	CORES_UNLOCK(&kinds_lock);
	return kind;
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

// The queue of every world, behind a lock of its own. Only the world itself takes out of it.
// An entry is a player that comes (f = NULL) or a message for one that should be there.
struct mail { struct map_session_data* sd; WorldMsg f; void* data; int char_id; };
struct inbox { struct mail* v; int num, max; pthread_mutex_t lock; };
static struct inbox* inbox;
static int inbox_waiting; // entries in all queues

// Who is on every map (or loads it), sd->people_pos = the place in the list.
struct people { struct map_session_data** v; int num, max; };
static struct people* people;

static struct mail* pauses; // what waits for the next general pause
static int pauses_num, pauses_max;
static pthread_mutex_t pauses_lock = PTHREAD_MUTEX_INITIALIZER;
static bool in_pause;

static struct { unsigned int arrived, forwarded, settled, sent, resent, lost, paused, stops; int most, pause_ms; } wm; // [WORLDMETRIC]
#define WM(what, n) __atomic_add_fetch(&wm.what, n, __ATOMIC_RELAXED)

static void mail_push(struct mail** v, int* num, int* max, struct mail m)
{
	if (*num >= *max) {
		*max = *max ? *max * 2 : 16;
		RECREATE(*v, struct mail, *max);
	}
	(*v)[(*num)++] = m;
}

// With the lock of inbox[w] held, if there are several cores.
static void inbox_put(int w, struct mail m)
{
	mail_push(&inbox[w].v, &inbox[w].num, &inbox[w].max, m);
	__atomic_add_fetch(&inbox_waiting, 1, __ATOMIC_RELAXED);
}

static void inbox_push(int w, struct mail m)
{
	CORES_LOCK(&inbox[w].lock);
	inbox_put(w, m);
	CORES_UNLOCK(&inbox[w].lock);
}

/// To the queue of the world that has the player, behind the player if it is on its way there (world_hand_over).
static void inbox_push_to(struct map_session_data* sd, struct mail m)
{
	for (;;) {
		int w = __atomic_load_n(&sd->world, __ATOMIC_ACQUIRE);
		CORES_LOCK(&inbox[w].lock);
		if (w == __atomic_load_n(&sd->world, __ATOMIC_ACQUIRE)) {
			inbox_put(w, m);
			CORES_UNLOCK(&inbox[w].lock);
			return;
		}
		CORES_UNLOCK(&inbox[w].lock);
	}
}

static struct mail inbox_take(int w, int i)
{
	struct mail m;
	CORES_LOCK(&inbox[w].lock);
	m = inbox[w].v[i];
	memmove(inbox[w].v + i, inbox[w].v + i + 1, (inbox[w].num - i - 1) * sizeof(m)); // the order stays
	inbox[w].num--;
	__atomic_sub_fetch(&inbox_waiting, 1, __ATOMIC_RELAXED);
	CORES_UNLOCK(&inbox[w].lock);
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

struct map_session_data** world_people_of(int m, int* num)
{
	*num = people[m + 1].num;
	return people[m + 1].v;
}

int world_people_num(int m)
{
	return people[m + 1].num;
}

// What world_each runs on every core.
static struct { void (*f)(t_tick tick); t_tick tick; int num; short m[MAX_MAP_PER_SERVER]; } each; // m: the maps with something to do

static void each_map(int m)
{
	int64 c0 = cores_clock();
	timer_cur_world = m + 1;
	each.f(each.tick);
	if (timer_after_hook)
		timer_after_hook();
	world_packet_over();
	CORES_SPENT(m + 1, c0);
	cores_point();
}

static void each_core(int core)
{
	int m, cur = timer_cur_world;

	gettick_nocache();
	for (m = 0; m < each.num; m++)
		if (CORE_OF(each.m[m] + 1) == core)
			each_map(each.m[m]);
	timer_cur_world = cur;
}

void world_each(void (*f)(t_tick tick), int (*num)(int m), t_tick tick)
{
	struct timespec a, b;
	double ms;
	int m, n, first = -1, cur = timer_cur_world;
	int64 work = 0;
	bool many = false;

	clock_gettime(CLOCK_MONOTONIC, &a);
	each.f = f;
	each.tick = tick;
	each.num = 0;
	for (m = 0; m < map_num; m++) {
		if ((n = num ? num(m) : world_people_num(m)) <= 0)
			continue;
		work += n;
		each.m[each.num++] = m;
		if (first < 0)
			first = CORE_OF(m + 1);
		else if (CORE_OF(m + 1) != first)
			many = true;
	}
	if (many && work >= CORES_FEW)
		cores_run(each_core);
	else
		for (m = 0; m < each.num; m++)
			each_map(each.m[m]);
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
	CORES_LOCK(&inbox[to].lock); // who sends to the player meanwhile finds it here, or in the queue there
	sd->transit = WT_QUEUED;
	__atomic_store_n(&sd->world, to, __ATOMIC_RELEASE);
	inbox_put(to, mail_player(sd));
	CORES_UNLOCK(&inbox[to].lock);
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
	WM(arrived, 1);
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
		WM(resent, 1);
		inbox_push_to(sd, m);
		return;
	}
	if (sd == NULL && m.char_id)
		WM(lost, 1);
	timer_cur_world = w;
	m.f(sd, m.data);
	timer_cur_world = cur;
	if (m.data)
		aFree(m.data);
}

void world_send(struct map_session_data* to, WorldMsg f, void* data)
{
	struct mail m = { NULL, f, data, to->status.char_id };

	if (inbox == NULL || in_pause || (__atomic_load_n(&to->world, __ATOMIC_ACQUIRE) == timer_cur_world && to->transit != WT_QUEUED)) {
		f(to, data);
		if (data)
			aFree(data);
		return;
	}
	WM(sent, 1);
	inbox_push_to(to, m);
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

	if (people == NULL || __atomic_load_n(&people[w].num, __ATOMIC_RELAXED) == 0)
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
	WM(sent, 1);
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
	CORES_LOCK(&pauses_lock);
	mail_push(&pauses, &pauses_num, &pauses_max, m);
	CORES_UNLOCK(&pauses_lock);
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
	WM(paused, n);
	ms = (int)DIFF_TICK(gettick_nocache(), t0);
	if (ms > wm.pause_ms)
		wm.pause_ms = ms;
}

/// What has come for world w so far, in the order it came; what comes meanwhile waits for the next round.
static void inbox_run(int w)
{
	int n;

	CORES_LOCK(&inbox[w].lock);
	n = inbox[w].num;
	CORES_UNLOCK(&inbox[w].lock);
	while (n-- > 0 && inbox[w].num) {
		struct mail m = inbox_take(w, 0);
		if (m.f)
			world_message(w, m);
		else if (m.sd->bl.m + 1 != w) { // another map (a GM, a party call) sent it on while it waited
			WM(forwarded, 1);
			CORES_LOCK(&inbox[m.sd->bl.m + 1].lock);
			__atomic_store_n(&m.sd->world, m.sd->bl.m + 1, __ATOMIC_RELEASE);
			inbox_put(m.sd->world, m);
			CORES_UNLOCK(&inbox[m.sd->bl.m + 1].lock);
		} else
			world_arrive(m.sd);
		if (cores_active && timer_after_hook) {
			timer_cur_world = w;
			timer_after_hook(); // sent away again by what it met there
		}
		cores_point();
	}
}

static void inbox_core(int core)
{
	int w;

	gettick_nocache();
	for (w = 1; w <= map_num; w++)
		if (CORE_OF(w) == core && __atomic_load_n(&inbox[w].num, __ATOMIC_RELAXED))
			inbox_run(w);
	timer_cur_world = 0;
}

/// How many cores have something in the queues of their maps (2 = more than one).
static int inbox_cores(void)
{
	int w, first = -1;

	for (w = 1; w <= map_num; w++)
		if (inbox[w].num) {
			if (first >= 0 && CORE_OF(w) != first)
				return 2;
			first = CORE_OF(w);
		}
	return first >= 0;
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
	if (inbox[0].num)
		inbox_run(0);
	if (cores_num() > 1 && inbox_waiting >= CORES_FEW && inbox_cores() > 1)
		cores_run(inbox_core);
	else
		for (w = 1; w <= map_num && inbox_waiting; w++)
			if (inbox[w].num)
				inbox_run(w);
	timer_cur_world = 0;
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
	WM(settled, 1);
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
static pthread_mutex_t touch_lock = PTHREAD_MUTEX_INITIALIZER;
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
	if (CORE_OF(m + 1) != core_id)
		cores_alone(); // another core has it: from here to the end of the callback it stands still
	CORES_LOCK(&touch_lock);
	if (touch_run != timer_metric_run || touch_func != timer_cur_func) { // the first one of this callback or packet
		touch_run = timer_metric_run;
		touch_func = timer_cur_func;
		WM(stops, 1);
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
			CORES_UNLOCK(&touch_lock);
			return;
		}
	}
	touch_lost++;
	CORES_UNLOCK(&touch_lock);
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

int map_cores = 1;
int map_cores_balance = 0; // hands a map to another core when their loads differ by so many percent of a core, 0 = never
int map_cores_shuffle = 0; // test: hands some map with players to another core every so many seconds, 0 = never

/*==========================================
 * Which core has which map. All a map owns (timers, queue, people) is kept by the map, so giving it to another core
 * is one number, written by a timer of the server: no core runs a map then.
 *------------------------------------------*/
#define BALANCE_MS 10000         // how often the loads are looked at
#define BALANCE_MOVES 8          // maps that may move at one look
#define BALANCE_REST_MS 600000   // a map that was moved stays for so long
#define BALANCE_TARGET 60        // percent: a core this busy gets no more maps
static struct core_map { int64 ns; int load; t_tick moved; } *core_map; // by world: spent at the last look, 1/100 % of a core
static t_tick balance_at;
static unsigned int moves_balance, moves_shuffle; // [WORLDMETRIC]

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
	if (cores_num() > 1) {
		unsigned int times, us;
		int c, load[CORES_MAX] = { 0 };
		for (c = 1; c <= map_num && core_map; c++)
			load[cores_of_world[c]] += core_map[c].load;
		for (c = 0; c < cores_num(); c++)
			ShowInfo("[WORLDMETRIC] core %d: the maps take %d.%d%% now\n", c, load[c] / 100, load[c] / 10 % 10);
		ShowInfo("[WORLDMETRIC] maps handed to another core: %u by load, %u by the shuffle\n", moves_balance, moves_shuffle);
		moves_balance = moves_shuffle = 0;
		cores_metric(&times, &us);
		ShowInfo("[WORLDMETRIC] %d cores; one had to be alone %u times, waited %u us for it on average\n", cores_num(), times, times ? us / times : 0);
	}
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

// The connection to the char-server: what the cores wrote for it meanwhile (chrif_fd).
static void side_flush(bool begin)
{
	int c;
	if (!begin)
		socket_side_flush(core_id, char_fd, true);
	else
		for (c = 0; c < cores_num(); c++) // what they had sent before comes before what this one does now
			if (c != core_id)
				socket_side_flush(c, char_fd, false);
}

static void round_over(void)
{
	int c;
	for (c = 0; c < cores_num(); c++)
		socket_side_flush(c, char_fd, true);
	map_freeblock_flush();
}

/// Whose packets these are: the core of the player's map, -1 = no player, or somebody who leaves.
static int core_of_session(int fd)
{
	struct map_session_data* sd = (struct map_session_data*)session[fd]->session_data;
	return sd == NULL || session[fd]->eof || sd->world == 0 || !sd->state.auth ? -1 : CORE_OF(sd->world);
}

static void map_to_core(int w, int to, const char* why, const int* load)
{
	ShowInfo("[CORES] %s: map %s (%d players, %d.%02d%%) from core %d (%d%%) to core %d (%d%%)\n", why, map[w-1].name, people[w].num,
		core_map[w].load / 100, core_map[w].load % 100, cores_of_world[w], load[cores_of_world[w]] / 100, to, load[to] / 100);
	cores_of_world[w] = (unsigned char)to;
	core_map[w].moved = gettick();
}

/// The load of every map and core since the last look.
static void cores_load(t_tick now, int* load)
{
	int w, ms = max(1, DIFF_TICK32(now, balance_at));

	memset(load, 0, CORES_MAX * sizeof(*load));
	for (w = 1; w <= map_num; w++) {
		int part = (int)((cores_world_ns[w] - core_map[w].ns) / 100 / ms);
		core_map[w].ns = cores_world_ns[w];
		core_map[w].load = (core_map[w].load + part) / 2; // one busy moment is no reason to move
		load[cores_of_world[w]] += core_map[w].load;
	}
	balance_at = now;
}

/// Gives the least busy core one map of the busiest one: the map that brings the two closest to each other. Never the
/// busiest map of that core: it stays, the smaller ones leave, until it has the core for itself.
static bool cores_balance_one(t_tick now, int* load)
{
	int c, w, best = 0, top = 0, from = 0, to = 0, gap;

	for (c = 1; c < cores_num(); c++) {
		if (load[c] > load[from]) from = c;
		if (load[c] < load[to]) to = c;
	}
	gap = load[from] - load[to];
	if (gap < map_cores_balance * 100)
		return false;
	for (w = 1; w <= map_num; w++)
		if (cores_of_world[w] == from && (top == 0 || core_map[w].load > core_map[top].load))
			top = w;
	for (w = 1; w <= map_num; w++)
		if (cores_of_world[w] == from && w != top && core_map[w].load > 0 && core_map[w].load < gap && load[to] + core_map[w].load < BALANCE_TARGET * 100
			&& (core_map[w].moved == 0 || DIFF_TICK(now, core_map[w].moved) > BALANCE_REST_MS)
			&& (best == 0 || abs(gap - 2 * core_map[w].load) < abs(gap - 2 * core_map[best].load)))
			best = w;
	if (best == 0 || core_map[best].load < 10) // nothing that would make a difference
		return false;
	map_to_core(best, to, "balance", load);
	load[from] -= core_map[best].load;
	load[to] += core_map[best].load;
	moves_balance++;
	return true;
}

static int cores_balance_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int load[CORES_MAX], i;
	t_tick now = gettick_nocache();

	cores_load(now, load);
	if (map_cores_balance > 0)
		for (i = 0; i < BALANCE_MOVES && cores_balance_one(now, load); i++)
			;
	return 0;
}

static int cores_shuffle_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int load[CORES_MAX] = { 0 }, w, n = 0, pick = 0, to;

	for (w = 1; w <= map_num; w++) {
		load[cores_of_world[w]] += core_map[w].load;
		if (people[w].num > 0 && rnd() % ++n == 0)
			pick = w;
	}
	if (pick) {
		to = rnd() % (cores_num() - 1);
		if (to >= cores_of_world[pick])
			to++;
		map_to_core(pick, to, "shuffle", load);
		moves_shuffle++;
	}
	return 0;
}

void world_cores_start(void)
{
	int w, n;

	if (map_cores <= 1)
		return;
	n = cores_init(map_cores, map_thread_init, map_thread_final);
	CREATE(cores_of_world, unsigned char, map_num + 1);
	for (w = 1; w <= map_num; w++)
		cores_of_world[w] = (unsigned char)((w - 1) % n);
	if (n > 1) {
		CREATE(cores_world_ns, int64, map_num + 1);
		CREATE(core_map, struct core_map, map_num + 1);
		balance_at = gettick_nocache();
		add_timer_func_list(cores_balance_timer, "cores_balance_timer");
		add_timer_interval(balance_at + BALANCE_MS, cores_balance_timer, 0, 0, BALANCE_MS);
		if (map_cores_shuffle > 0) {
			add_timer_func_list(cores_shuffle_timer, "cores_shuffle_timer");
			add_timer_interval(balance_at + map_cores_shuffle * 1000, cores_shuffle_timer, 0, 0, map_cores_shuffle * 1000);
		}
	}
	cores_alone_hook = side_flush;
	cores_end_hook = round_over;
	socket_core_hook = core_of_session;
	ShowStatus("[multicore] the maps run on %d cores.\n", n);
}

void world_init(void)
{
	int w;
	timer_set_worlds(map_num + 1);
	timer_world_hook = world_of_timer;
	CREATE(inbox, struct inbox, map_num + 1);
	for (w = 0; w <= map_num; w++)
		pthread_mutex_init(&inbox[w].lock, NULL);
	CREATE(people, struct people, map_num + 1);
	timer_round_hook = world_round;
	add_timer_func_list(world_metric_timer, "world_metric_timer");
	add_timer_interval(gettick() + METRIC_MS, world_metric_timer, 0, 0, METRIC_MS);
}

void world_thread_final(void)
{
	if (leaving) aFree(leaving);
	leaving = NULL;
	leaving_num = leaving_max = 0;
}

void world_final(void)
{
	int w, i;
	world_metric();
	cores_final();
	if (cores_of_world) aFree(cores_of_world);
	cores_of_world = NULL;
	if (cores_world_ns) aFree(cores_world_ns);
	cores_world_ns = NULL;
	if (core_map) aFree(core_map);
	core_map = NULL;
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
	world_thread_final();
	for (i = 0; i < pauses_num; i++)
		if (pauses[i].data)
			aFree(pauses[i].data);
	if (pauses) aFree(pauses);
	pauses = NULL;
	pauses_num = pauses_max = 0;
	inbox = NULL;
	inbox_waiting = 0;
}
