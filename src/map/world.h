// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
//
// [multicore] Every map is a world of its own: its timers, its units, later its queue and its core. World 0 is the
// server itself, world m+1 is map m; timer_cur_world (timer.h) is the one whose code runs now. This file knows which
// world a timer belongs to, moves a unit's timers when the unit changes maps, and counts the places where code of one
// map reaches into another one: each of them must become a message before a second core may run ([WORLDMETRIC]).
#ifndef _WORLD_H_
#define _WORLD_H_

struct block_list;
struct map_session_data;

// How a player changes maps. pc_setpos sets the new place at once (the script or the skill that did it reads it),
// takes the player off the old map and calls world_leave. The old map still owns the player until the callback or the
// packet that runs now is over; then it packs the timers and the sleeping scripts and puts the player into the queue
// of the new map (world_hand_over), and does not touch it any more. The new map takes the player out of its queue at
// the start of its round (world_arrive). Packets of the client wait in the buffer meanwhile.
enum world_transit { WT_HOME = 0, WT_LEAVING, WT_QUEUED };

/// Whose the unit is: a player's by its owner, a pet's, homunculus' or mercenary's by its master's, else its map's.
int world_of(struct block_list* bl);
void world_leave(struct map_session_data* sd);
/// Ends the way of this player / of all players at once: logout, reload.
void world_settle_sd(struct map_session_data* sd);
void world_settle(void);

/// What a map wants of a player that may be on another one. f runs in the world that owns the player then: at once if
/// that is the current one, else from the queue of the player's map, behind the player if it is on its way there.
/// sd = NULL when the player has logged out meanwhile. data (aMalloc'ed or NULL) belongs to the message.
typedef void (*WorldMsg)(struct map_session_data* sd, void* data);
void world_send(struct map_session_data* to, WorldMsg f, void* data);
void world_send_char(int char_id, WorldMsg f, void* data);

/// What every map does at the same interval (AI, healing, ground skills): f(tick) runs in each map where num(m) > 0,
/// at once. The timers of the server call it; num = NULL: the maps with players.
void world_each(void (*f)(t_tick tick), int (*num)(int m), t_tick tick);
int world_people_num(int m);

/// To every map that has players: f(NULL, copy of data) runs in each and looks at its people with world_people.
void world_send_all(WorldMsg f, const void* data, size_t len);
/// To one map, if it has players.
void world_send_map(int m, WorldMsg f, const void* data, size_t len);
/// The players of the world that runs now, those still loading the map included.
struct map_session_data** world_people(int* num);
/// The same of map m.
struct map_session_data** world_people_of(int m, int* num);
/// The same, only those who play: past the login, not on the way out, with a client if asked for.
struct map_session_data* world_player(int i, bool client);
/// The player leaves the server: no map's any more.
void world_gone(struct map_session_data* sd);

/// The general pause: f runs between two rounds, when no map works and nobody is on the way; it may touch every map.
/// For what is rare: GM commands on others, the start of a siege. sd = the player it came from, NULL if gone.
void world_pause(struct map_session_data* sd, WorldMsg f, void* data);
/// True if what runs now may touch every map (the pause, the server itself while there is one core).
bool world_all_mine(void);
bool world_in_pause(void);


void world_init(void);   // once the maps are known, before any npc runs
void world_final(void);
void world_thread_final(void); // each core at its end
extern int map_cores, map_cores_balance, map_cores_shuffle; // conf/map_athena.conf
void world_cores_start(void); // everything is loaded: from now on the maps run on map_cores cores
/// The unit went from map old_m to bl->m: its timers go along.
void world_unit_moved(struct block_list* bl, int old_m);
/// Code of the current world touches map m; who = the function it happens in, what = how.
void world_touch(int m, const char* who, const char* what);
void world_packet_over(void); // the next touch is another packet's
/// How many timers of the unit are waiting in a world it is not in (must be 0; test builds and the metric).
int world_strays(struct block_list* bl);

#endif
