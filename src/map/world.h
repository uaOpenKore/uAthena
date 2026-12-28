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


void world_init(void);   // once the maps are known, before any npc runs
void world_final(void);
/// The unit went from map old_m to bl->m: its timers go along.
void world_unit_moved(struct block_list* bl, int old_m);
/// Code of the current world touches map m; who = the function it happens in, what = how.
void world_touch(int m, const char* who, const char* what);
/// How many timers of the unit are waiting in a world it is not in (must be 0; test builds and the metric).
int world_strays(struct block_list* bl);

#endif
