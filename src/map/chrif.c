// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include "../common/cbasetypes.h"
#include "../common/malloc.h"
#include "../common/socket.h"
#include "../common/timer.h"
#include "../common/nullpo.h"
#include "../common/showmsg.h"

#include "map.h"
#include "battle.h"
#include "clif.h"
#include "intif.h"
#include "npc.h"
#include "pc.h"
#include "status.h"
#include "mercenary.h"
#include "mercenary_soldier.h"	// [Backport] hired mercenary: persist it in chrif_save like the homunculus
#include "storage.h"			// [Multi-mapserver] evict this server's stale storage cache on terminal save
#include "chrif.h"
#include "autotrade.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <poll.h>

struct dbt *auth_db;

static const int packet_len_table[0x3d] = { // U - used, F - free
	60, 3,-1,27,10,-1, 6,-1,	// 2af8-2aff: U->2af8, U->2af9, U->2afa, U->2afb, U->2afc, U->2afd, U->2afe, U->2aff
	 6,-1,18, 7,-1,35,30,10,	// 2b00-2b07: U->2b00, U->2b01, U->2b02, U->2b03, U->2b04, U->2b05, U->2b06, U->2b07
	 6,30,-1,10,86, 7,44,34,	// 2b08-2b0f: U->2b08, U->2b09, U->2b0a, U->2b0b, U->2b0c, U->2b0d, U->2b0e, U->2b0f
	11,-1,10, 6,11,-1, 0,10,	// 2b10-2b17: U->2b10, U->2b11, U->2b12, U->2b13, U->2b14, U->2b15, U->2b16, U->2b17
	-1,-1,-1,-1,-1,-1, 2, 7,	// 2b18-2b1f: U->2b18, U->2b19, U->2b1a, U->2b1b, U->2b1c, U->2b1d, U->2b1e, U->2b1f
	-1,10, 8,-1, 6,-1,-1,-1,	// 2b20-2b27: U->2b20, U->2b21, U->2b22, U->2b23, U->2b24, U->2b25, U->2b26, U->2b27
};

//Used Packets:
//2af8: Outgoing, chrif_connect -> 'connect to charserver / auth @ charserver'
//2af9: Incomming, chrif_connectack -> 'answer of the 2af8 login(ok / fail)'
//2afa: Outgoing, chrif_sendmap -> 'sending our maps'
//2afb: Incomming, chrif_sendmapack -> 'Maps received successfully / or not ..'
//2afc: Outgoing, chrif_scdata_request -> request sc_data for pc_authok'ed char. <- new command reuses previous one.
//2afd: Incomming, chrif_authok -> 'character selected, add to auth db'
//2afe: Outgoing, send_usercount_tochar -> 'sends player count of this map server to charserver'
//2aff: Outgoing, send_users_tochar -> 'sends all actual connected character ids to charserver'
//2b00: Incomming, map_setusers -> 'set the actual usercount? PACKET.2B COUNT.L.. ?' (not sure)
//2b01: Outgoing, chrif_save -> 'charsave of char XY account XY (complete struct)'
//2b02: Outgoing, chrif_charselectreq -> 'player returns from ingame to charserver to select another char.., this packets includes sessid etc' ? (not 100% sure)
//2b03: Incomming, clif_charselectok -> '' (i think its the packet after enterworld?) (not sure)
//2b04: Incomming, chrif_recvmap -> 'getting maps from charserver of other mapserver's'
//2b05: Outgoing, chrif_changemapserver -> 'Tell the charserver the mapchange / quest for ok...'
//2b06: Incomming, chrif_changemapserverack -> 'awnser of 2b05, ok/fail, data: dunno^^'
//2b07: Incoming, clif_updatemaxid -> Received when updating the max account/char known
//2b08: Outgoing, chrif_searchcharid -> '...'
//2b09: Incomming, map_addchariddb -> 'Adds a name to the nick db'
//2b0a: Outgoing, chrif_changegm -> 'level change of acc/char XY'
//2b0b: Incomming, chrif_changedgm -> 'answer of 2b0a..'
//2b0c: Outgoing, chrif_changeemail -> 'change mail address ...'
//2b0d: Incomming, chrif_changedsex -> 'Change sex of acc XY'
//2b0e: Outgoing, chrif_char_ask_name -> 'Do some operations (change sex, ban / unban etc)'
//2b0f: Incomming, chrif_char_ask_name_answer -> 'answer of the 2b0e'
//2b10: Outgoing, chrif_updatefamelist -> 'Update the fame ranking lists and send them'
//2b11: Outgoing, chrif_changesex -> 'change sex of acc X'
//2b12: Incomming, chrif_divorce -> 'divorce a wedding of charid X and partner id X'
//2b13: Incomming, chrif_accountdeletion -> 'Delete acc XX, if the player is on, kick ....'
//2b14: Incomming, chrif_accountban -> 'not sure: kick the player with message XY'
//2b15: Incomming, chrif_recvgmaccounts -> 'receive gm accs from charserver (seems to be incomplete !)'
//2b16: Outgoing, chrif_ragsrvinfo -> 'sends motd / rates ....'
//2b17: Outgoing, chrif_char_offline -> 'tell the charserver that the char is now offline'
//2b18: Outgoing, chrif_char_reset_offline -> 'set all players OFF!'
//2b19: Outgoing, chrif_char_online -> 'tell the charserver that the char .. is online'
//2b1a: Outgoing, chrif_buildfamelist -> 'Build the fame ranking lists and send them'
//2b1b: Incomming, chrif_recvfamelist -> 'Receive fame ranking lists'
//2b1c: Outgoing, chrif_save_scdata -> 'Send sc_data of player for saving.'
//2b1d: Incomming, chrif_load_scdata -> 'received sc_data of player for loading.'
//2b1e: Incoming, chrif_update_ip -> 'Reqest forwarded from char-server for interserver IP sync.' [Lance]
//2b1f: Incomming, chrif_disconnectplayer -> 'disconnects a player (aid X) with the message XY ... 0x81 ..' [Sirius]
//2b20: Incomming, chrif_removemap -> 'remove maps of a server (sample: its going offline)' [Sirius]
//2b21: Incomming, chrif_save_ack. Returned after a character has been "final saved" on the char-server. [Skotlex]
//2b22: Incomming, chrif_updatefamelist_ack. Updated one position in the fame list.
//2b24: Incomming, pc_playlimit_setdate. The current day of the daily play-time limit (0 = off). [playlimit]
//2b25: Outgoing, chrif_autotrade_load. Load a kept autotrade shop's character without a login. [autotrade]
//2b26: Incomming, autotrade_restore_ack. That character (or a refusal). [autotrade]
//2b27: Outgoing, chrif_autotrade_notonline. A character is an autotrader now: not online. [autotrade]

int chrif_connected = 0;
int char_fd = 0; //Using 0 instead of -1 is safer against crashes. [Skotlex]
int srvinfo;
static char char_ip_str[128];
static uint32 char_ip = 0;
static uint16 char_port = 6121;
static char userid[NAME_LENGTH], passwd[NAME_LENGTH];
static int chrif_state = 0;
static int char_init_done = 0;
int other_mapserver_count=0; //Holds count of how many other map servers are online (apart of this instance) [Skotlex]

//Interval at which map server pushes its full online-char list to the char-server. Lowered from
//3600000 (1h) to 60000 (60s) so the char-server can reconcile ghost online-flags within minutes
//instead of up to an hour. The list is ~8 bytes/online-player, so 60s is cheap. Keep in sync with
//ONLINE_SYNC_INTERVAL_MS in char_sql/char.c. [auth-resilience B3]
#define CHECK_INTERVAL 60000
//Interval at which map server sends number of connected users. [Skotlex]
#define USERS_PER_PACKET 8000 // of 0x2aff
#define UPDATE_INTERVAL 10000
//This define should spare writing the check in every function. [Skotlex]
#define chrif_check(a) { if(!chrif_isconnected()) return a; }


// sets char-server's user id
void chrif_setuserid(char *id)
{
	memcpy(userid, id, NAME_LENGTH);
}

// sets char-server's password
void chrif_setpasswd(char *pwd)
{
	memcpy(passwd, pwd, NAME_LENGTH);
}

// security check, prints warning if using default password
void chrif_checkdefaultlogin(void)
{
	if (strcmp(userid, "s1")==0 && strcmp(passwd, "p1")==0) {
		ShowError("Using the default user/password s1/p1 is NOT RECOMMENDED.\n");
		ShowNotice("Please edit your 'login' table to create a proper inter-server user/password (gender 'S')\n");
		ShowNotice("and then edit your user/password in conf/map_athena.conf (or conf/import/map_conf.txt)\n");
	}
}

// sets char-server's ip address
int chrif_setip(const char* ip)
{
	char ip_str[16];
	char_ip = host2ip(ip);
	if (!char_ip) {
		ShowWarning("Failed to Resolve Char Server Address! (%s)\n", ip);
		return 0;
	}
	strncpy(char_ip_str, ip, sizeof(char_ip_str));
	ShowInfo("Char Server IP Address : '"CL_WHITE"%s"CL_RESET"' -> '"CL_WHITE"%s"CL_RESET"'.\n", ip, ip2str(char_ip, ip_str));
	return 1;
}

// sets char-server's port number
void chrif_setport(uint16 port)
{
	char_port = port;
}

// says whether the char-server is connected or not
int chrif_isconnected(void)
{
	return (char_fd > 0 && session[char_fd] != NULL && chrif_state == 2);
}

/*==========================================
 * Saves character data.
 * Flag = 1: Character is quitting
 * Flag = 2: Character is changing map-servers
 *------------------------------------------*/
int chrif_save(struct map_session_data *sd, int flag)
{
	nullpo_retr(-1, sd);

	status_calc_pc_flush(sd);	// [perf 7] run any pending deferred equip-swap recompute before snapshotting

	// Snapshot the LIVE state (position -> last_point, hp/sp from battle_status, mount/cart/falcon option,
	// clothes) into sd->status before saving. Must run on autosave (flag 0) AND on quit/logout (flag 1) --
	// the old `if(!flag)` skipped it on quit, so a disconnect saved the STALE last autosave snapshot: the
	// logout position was wrong and hp/sp/mount could rewind (S.: "при дисконнекте плохо сохраняются данные
	// чара - последняя точка местонахождения, возможно и другие данные"). pc_makesavestatus already keeps a
	// JAILED player in place (SC_JAILED early-return) and relocates on nosave maps, so it is safe here.
	// EXCEPT flag 2 (cross-server hop): pc_setpos already synced hp/sp + option and the char-server sets the
	// destination position from the 0x2b05 packet -- makesavestatus would stamp last_point to the OLD map. So
	// keep skipping it there (see the matching note in pc_setpos).
	if (flag != 2)
		pc_makesavestatus(sd);

	if(!chrif_isconnected())
	{
		if (flag) sd->state.finalsave = 1; //Will save character on reconnect.
		return -1;
	}

	if (sd->state.finalsave)
		return -1; //Refuse to save a char already tagged for final saving. [Skotlex]
	//For data sync
	if (sd->state.storage_flag == 1)
		storage_storage_save(sd->status.account_id, flag);
	else if (sd->state.storage_flag == 2)
		storage_guild_storagesave(sd->status.account_id, sd->status.guild_id, flag);
	{
		int had_guild_storage_open = (sd->state.storage_flag == 2);  // capture before the reset below
		if (flag) sd->state.storage_flag = 0; //Force close it.

		// [Multi-mapserver storage-loss FIX] Each map-server keeps its OWN account2storage /
		// guild2storage cache (storage_db / guild_storage_db). storage_storageopen REUSES a resident
		// cache instead of reloading from the char-server, and the cache was NEVER evicted when the
		// player left this server -> on a later open (after the player edited storage on the OTHER
		// server) this server serves its STALE copy and saving it clobbers the other server's changes,
		// so items moved into storage vanish (S.: "хранилища теряют итемы при переходе между серверами
		// (аккаунт и гильдийское)"). On any terminal save (quit=1 or cross-server=2) drop this server's
		// cached copies so the next open reloads fresh from the authoritative char-server SQL. The
		// pending async save already memcpy'd the data into the inter-server FIFO, so eviction is safe.
		if (flag) {
			// per-account cache: only this player uses it. [autotrade] Not an autotrade shop's save: the shop has
			// its own unit id and its account may be played meanwhile (another character with the storage open).
			if (!sd->state.autotrade)
				storage_delete(sd->status.account_id);
			// Guild storage cache is SHARED by all guild members on this server. Evict only when THIS
			// player owned the open storage, or nobody currently has it open -- never yank it out from
			// under another member mid-session.
			if (sd->status.guild_id) {
				struct guild_storage *gs = guild2storage2(sd->status.guild_id);
				if (gs && (had_guild_storage_open || !gs->storage_status))
					guild_storage_delete(sd->status.guild_id);
			}
		}
	}

	//Saving of registry values. 
	if (sd->state.reg_dirty&4)
		intif_saveregistry(sd, 3); //Save char regs
	if (sd->state.reg_dirty&2)
		intif_saveregistry(sd, 2); //Save account regs
	if (sd->state.reg_dirty&1)
		intif_saveregistry(sd, 1); //Save account2 regs

	WFIFOHEAD(chrif_fd(), sizeof(sd->status) + 13);
	WFIFOW(chrif_fd(),0) = 0x2b01;
	WFIFOW(chrif_fd(),2) = sizeof(sd->status) + 13;
	WFIFOL(chrif_fd(),4) = sd->status.account_id;
	WFIFOL(chrif_fd(),8) = sd->status.char_id;
	WFIFOB(chrif_fd(),12) = (flag==1)?1:0; //Flag to tell char-server this character is quitting.
	memcpy(WFIFOP(chrif_fd(),13), &sd->status, sizeof(sd->status));
	WFIFOSET(chrif_fd(), WFIFOW(chrif_fd(),2));

	if (sd->hd && merc_is_hom_active(sd->hd))
		merc_save(sd->hd);

	// [Backport] Persist the hired mercenary here too. Its live HP/SP + remaining life_time were saved
	// ONLY from unit_free() (final logout), so it was never autosaved and NOT saved on a cross-server
	// transfer (chrif_save(sd,2)) -> the dest re-loaded stale merc data (old HP, reverted lifetime),
	// the same gap fixed for hp/sp + sc_data. Mirror the homunculus save above; mercenary_save syncs
	// hp/sp/life_time internally. Guard on a still-valid contract (lifetime > 0), like unit_free. (S.)
	if (sd->md && mercenary_get_lifetime(sd->md) > 0)
		mercenary_save(sd->md);

	// [Backport] Persist the pet here too, same gap/parity as the homunculus + mercenary above (S.
	// audit: "петов также сделал сохранение?"). The pet was saved ONLY from unit_free()/feed/hatch —
	// never on autosave (chrif_save,0) nor on a cross-server hop (chrif_save,2) — so a crash reverted
	// its hunger/intimacy and a server change relied on map_quit's cleanup timing. pd->pet.* fields are
	// live (updated in place, no hp/sp-style sync needed). intimate>0 mirrors unit_free's save guard;
	// intimate<=0 is a runaway pet that unit_free deletes, so don't persist it here.
	if (sd->pd && sd->pd->pet.intimate > 0)
		intif_save_petdata(sd->pd->pet.account_id, &sd->pd->pet);

	// Only logs that arrived from the char-server: it replaces the stored log with the one sent, so saving a
	// log that never arrived (a DB error, a session gone before the reply) would delete the stored entries.
	if (sd->save_quest && sd->state.questlog_loaded)
		intif_quest_save(sd);

	if (sd->save_achievement && sd->state.achievements_loaded)
		intif_achievement_save(sd);

	if (flag)
		sd->state.finalsave = 1; //Mark the last save as done.
	return 0;
}

// connects to char-server (plaintext)
int chrif_connect(int fd)
{
	ShowStatus("Logging in to char server...\n");
	WFIFOHEAD(fd,60);
	WFIFOW(fd,0) = 0x2af8;
	memcpy(WFIFOP(fd,2), userid, NAME_LENGTH);
	memcpy(WFIFOP(fd,26), passwd, NAME_LENGTH);
	WFIFOL(fd,50) = 0;
	WFIFOL(fd,54) = htonl(clif_getip());
	WFIFOW(fd,58) = htons(clif_getport());
	WFIFOSET(fd,60);

	return 0;
}

// sends maps to char-server
int chrif_sendmap(int fd)
{
	int i;
	ShowStatus("Sending maps to char server...\n");
	WFIFOHEAD(fd, 4 + map_num * 4);
	WFIFOW(fd,0) = 0x2afa;
	for(i = 0; i < map_num; i++)
		WFIFOW(fd,4+i*4) = map[i].index;
	WFIFOW(fd,2) = 4 + i * 4;
	WFIFOSET(fd,WFIFOW(fd,2));

	return 0;
}

// receive maps from some other map-server (relayed via char-server)
int chrif_recvmap(int fd)
{
	int i, j;
	uint32 ip = ntohl(RFIFOL(fd,4));
	uint16 port = ntohs(RFIFOW(fd,8));

	for(i = 10, j = 0; i < RFIFOW(fd,2); i += 4, j++) {
		map_setipport(RFIFOW(fd,i), ip, port);
	}
	if (battle_config.etc_log)
		ShowStatus("Received maps from %d.%d.%d.%d:%d (%d maps)\n", CONVIP(ip), port, j);

	other_mapserver_count++;
	return 0;
}

// remove specified maps (used when some other map-server disconnects)
int chrif_removemap(int fd)
{
	int i, j;
	uint32 ip =  RFIFOL(fd,4);
	uint16 port = RFIFOW(fd,8);

	for(i = 10, j = 0; i < RFIFOW(fd, 2); i += 4, j++)
		map_eraseipport(RFIFOW(fd, i), ip, port);

	other_mapserver_count--;
	if(battle_config.etc_log)
		ShowStatus("remove map of server %d.%d.%d.%d:%d (%d maps)\n", CONVIP(ip), port, j);
	return 0;
}

// received after a character has been "final saved" on the char-server
int chrif_save_ack(int fd)
{
	struct map_session_data *sd;
	sd = map_id2sd_char(RFIFOL(fd,2), RFIFOL(fd,6)); // [autotrade] a shop's save ack finds the shop, not the account

	if (sd && sd->status.char_id == RFIFOL(fd,6))
		map_quit_ack(sd);
	return 0;
}

// request to move a character between mapservers
int chrif_changemapserver(struct map_session_data* sd, short map, int x, int y, uint32 ip, uint16 port)
{
	nullpo_retr(-1, sd);

	chrif_check(-1);

	if (other_mapserver_count < 1)
	{	//No other map servers are online!
		clif_authfail_fd(sd->fd, 0);
		return -1;
	}

	WFIFOHEAD(chrif_fd(),35);
	WFIFOW(chrif_fd(), 0) = 0x2b05;
	WFIFOL(chrif_fd(), 2) = sd->bl.id;
	WFIFOL(chrif_fd(), 6) = sd->login_id1;
	WFIFOL(chrif_fd(),10) = sd->login_id2;
	WFIFOL(chrif_fd(),14) = sd->status.char_id;
	WFIFOW(chrif_fd(),18) = map;
	WFIFOW(chrif_fd(),20) = x;
	WFIFOW(chrif_fd(),22) = y;
	WFIFOL(chrif_fd(),24) = htonl(ip);
	WFIFOW(chrif_fd(),28) = htons(port);
	WFIFOB(chrif_fd(),30) = sd->status.sex;
	WFIFOL(chrif_fd(),31) = 0; // sd's IP, not used anymore
	WFIFOSET(chrif_fd(),35);

	return 0;
}

/// map-server change request acknowledgement (positive or negative)
/// R 2b06 <account_id>.L <login_id1>.L <login_id2>.L <char_id>.L <map_index>.W <x>.W <y>.W <ip>.L <port>.W
int chrif_changemapserverack(int account_id, int login_id1, int login_id2, int char_id, short map_index, short x, short y, uint32 ip, uint16 port)
{
	struct map_session_data *sd;
	sd = map_id2sd(account_id);

	if (sd == NULL || sd->status.char_id != char_id)
		return -1;

	if (login_id1 == 1) {
		if (battle_config.error_log)
			ShowError("map server change failed.\n");
		clif_authfail_fd(sd->fd, 0);
		return 0;
	}

	clif_changemapserver(sd, map_index, x, y, ntohl(ip), ntohs(port));

	//Player has been saved already, remove him from memory. [Skotlex]
	map_quit(sd);
	map_quit_ack(sd);
	return 0;
}

/*==========================================
 *
 *------------------------------------------*/
int chrif_connectack(int fd)
{
	if (RFIFOB(fd,2)) {
		ShowFatalError("Connection to char-server failed %d.\n", RFIFOB(fd,2));
		exit(1);
	}
	ShowStatus("Successfully logged on to Char Server (Connection: '"CL_WHITE"%d"CL_RESET"').\n",fd);
	chrif_state = 1;
	chrif_connected=1;

	chrif_sendmap(fd);

	ShowStatus("Event '"CL_WHITE"OnCharIfInit"CL_RESET"' executed with '"CL_WHITE"%d"CL_RESET"' NPCs.\n", npc_event_doall("OnCharIfInit"));
	ShowStatus("Event '"CL_WHITE"OnInterIfInit"CL_RESET"' executed with '"CL_WHITE"%d"CL_RESET"' NPCs.\n", npc_event_doall("OnInterIfInit"));
	if(!char_init_done) {
		char_init_done = 1;
		ShowStatus("Event '"CL_WHITE"OnInterIfInitOnce"CL_RESET"' executed with '"CL_WHITE"%d"CL_RESET"' NPCs.\n", npc_event_doall("OnInterIfInitOnce"));
	}

	return 0;
}

/*==========================================
 *
 *------------------------------------------*/
int chrif_sendmapack(int fd)
{
	if (RFIFOB(fd,2)) {
		ShowFatalError("chrif : send map list to char server failed %d\n", RFIFOB(fd,2));
		exit(1);
	}

	memcpy(wisp_server_name, RFIFOP(fd,3), NAME_LENGTH);
	ShowStatus("Map sending complete. Map Server is now online.\n");
	chrif_state = 2;

	//If there are players online, send them to the char-server. [Skotlex]
	send_users_tochar(-1, gettick(), 0, 0);
	autotrade_restore_start(); // [autotrade] the kept shops come back (once, at the first connection)
	
	//Re-save any storages that were modified in the disconnection time. [Skotlex]
	do_reconnect_map();
	do_reconnect_storage();

	return 0;
}

/*==========================================
 * Request sc_data from charserver [Skotlex]
 *------------------------------------------*/
int chrif_scdata_request(int account_id, int char_id)
{
#ifdef ENABLE_SC_SAVING
	chrif_check(-1);

	WFIFOHEAD(chrif_fd(),10);
	WFIFOW(chrif_fd(),0) = 0x2afc;
	WFIFOL(chrif_fd(),2) = account_id;
	WFIFOL(chrif_fd(),6) = char_id;
	WFIFOSET(chrif_fd(),10);
#endif
	return 0;
}

/*==========================================
 * new auth system [Kevin]
 *
 * [auth-queue] One auth_db node per account, in one of three shapes:
 *   waiting : sd != NULL      - the client is on the map, its char data has not come yet
 *   parked  : char_dat != NULL - the char data came first, the client has not connected yet
 *   retry   : retry == 1       - the data came while the same char was still on this map (stale,
 *                                discarded); its client gets code 8 and logs in again
 * Rules (ТЗ «разрывы связи», п.1-7): a node never outlives its connection, a node is matched to its
 * connection by fd + sd + auth_seq + account, char data from the char-server is never silently lost,
 * and a session that went through pc_authok is never authed or refused again.
 *------------------------------------------*/

// [auth-queue] (ТЗ п.2) Is the session a waiting node points at still THAT connection? fd + pointer alone
// are not enough: when a session closes, its fd number and its freed map_session_data block go straight
// to the next connection, so the old check (session[fd]->session_data == node->sd) took a stranger for
// the waiting client and pc_authfail kicked him (ТЗ Причина 1). auth_seq is never reused. A session that
// already went through pc_authok is not waiting any more either.
static bool chrif_auth_node_alive(struct auth_node* node)
{
	struct map_session_data* sd = node->sd;
	if (sd == NULL || !session_isValid(node->fd) || session[node->fd]->session_data != sd)
		return false;
	// sd is the live session_data of node->fd here, so it is safe to dereference
	return (sd->auth_seq == node->auth_seq && sd->bl.id == node->account_id
		&& !sd->state.authok && !sd->state.auth);
}

// [auth-queue] Remove the node of account_id together with its parked char data.
static void chrif_auth_node_remove(int account_id)
{
	struct auth_node* node = (struct auth_node*)idb_get(auth_db, account_id);
	if (node == NULL)
		return;
	if (node->char_dat)
		aFree(node->char_dat);
	idb_remove(auth_db, account_id);
}

// [auth-queue] (ТЗ п.1) An unauthenticated session is going away (map_quit, !state.auth): remove the
// waiting node of THIS connection, so it cannot outlive it and later match whoever inherits the fd.
void chrif_auth_delete_sd(struct map_session_data* sd)
{
	struct auth_node* node = (struct auth_node*)idb_get(auth_db, sd->bl.id);
	if (node && node->sd == sd && node->auth_seq == sd->auth_seq)
		chrif_auth_node_remove(sd->bl.id);
}

// [auth-queue] Park the char data of the 0x2afd packet at fd until its client connects.
static void chrif_auth_park(int fd)
{
	struct auth_node* node = (struct auth_node *)aCalloc(1,sizeof(struct auth_node));
	node->char_dat = (struct mmo_charstatus *) aCalloc(1,sizeof(struct mmo_charstatus));
	node->account_id=RFIFOL(fd, 4);
	node->login_id1=RFIFOL(fd, 8);
	node->connect_until_time=RFIFOL(fd, 12);
	node->login_id2=RFIFOL(fd, 16);
	memcpy(node->char_dat,RFIFOP(fd, 20),sizeof(struct mmo_charstatus));
	node->node_created=gettick();
	uidb_put(auth_db, node->account_id, node);
}

// [auth-queue] Retry marker for a login whose data was stale (see chrif_authok).
static void chrif_auth_mark_retry(int account_id, int login_id1)
{
	struct auth_node* node = (struct auth_node *)aCalloc(1,sizeof(struct auth_node));
	node->account_id = account_id;
	node->login_id1 = login_id1;
	node->retry = 1;
	node->node_created = gettick();
	uidb_put(auth_db, account_id, node);
}

void chrif_authreq(struct map_session_data *sd)
{
	struct auth_node *node = (struct auth_node*)idb_get(auth_db, sd->bl.id);

	if (node && node->retry && node->login_id1 == sd->login_id1) {
		// [auth-queue] (ТЗ п.4) This login's data came while the same character was still on the map, so it
		// was stale and was not kept. Tell the client to log in again now (code 8, "still recognizes last
		// login") instead of leaving it waiting for data that will never come.
		ShowWarning("[DCMETRIC] authreq_retry: aid=%d its data came while the char was still online -> code 8, client logs in again\n", sd->bl.id);
		chrif_auth_node_remove(sd->bl.id);
		clif_authfail_fd(sd->fd, 8);
		return;
	}

	if (node && node->char_dat) {
		if (node->login_id1 == sd->login_id1)
		{	//auth ok
			pc_authok(sd, node->login_id2, node->connect_until_time, node->char_dat);
			chrif_auth_node_remove(sd->bl.id);
			return;
		}
		// [auth-queue] (ТЗ п.5) The parked data belongs to another login (an earlier character select whose
		// client never came). Do not refuse this session: drop the old data, let it wait for its own.
		ShowWarning("[DCMETRIC] authreq_replace: aid=%d parked data is for another login (lid1 %d, client lid1 %d) -> client waits for its own data\n",
			sd->bl.id, node->login_id1, sd->login_id1);
		chrif_auth_node_remove(sd->bl.id);
	}
	else if (node && node->sd) {
		if (chrif_auth_node_alive(node)) {
			// Another open connection is already waiting for this account: keep it, refuse this one. The
			// char-server is NOT told "offline" -- the account is still logging in through that connection.
			ShowWarning("[DCMETRIC] authreq_dup: aid=%d connection fd=%d is already waiting for this account -> new fd=%d refused\n",
				sd->bl.id, node->fd, sd->fd);
			pc_authfail(sd);
			return;
		}
		// A waiting node whose connection is gone (should not survive map_quit any more): replace it.
		ShowWarning("[DCMETRIC] authreq_stale: aid=%d waiting node of a closed connection (fd %d) -> replaced\n", sd->bl.id, node->fd);
		chrif_auth_node_remove(sd->bl.id);
	}
	else if (node) // retry marker of another login
		chrif_auth_node_remove(sd->bl.id);

	//data from char server has not arrived yet.
	node = (struct auth_node*)aCalloc(1,sizeof(struct auth_node));
	node->sd = sd;
	node->fd = sd->fd;
	node->auth_seq = sd->auth_seq;
	node->account_id = sd->bl.id;
	node->login_id1 = sd->login_id1;
	node->node_created = gettick();
	uidb_put(auth_db, sd->bl.id, node);
}

//character selected, insert into auth db
void chrif_authok(int fd)
{
	int account_id = RFIFOL(fd, 4);
	int login_id1 = RFIFOL(fd, 8);
	struct mmo_charstatus *status = (struct mmo_charstatus *)RFIFOP(fd, 20);
	struct auth_node *node = (struct auth_node*)idb_get(auth_db, account_id);
	bool waiting = (node != NULL && chrif_auth_node_alive(node));
	TBL_PC* sd;

	//Check if we don't already have player data in our server
	//(prevents data that is to be saved from being overwritten by
	//this received status data if this auth is later successful) [Skotlex]
	if ((sd = map_id2sd(account_id)) != NULL && sd->state.auth && sd->status.char_id == status->char_id)
	{
		// [auth-queue] (ТЗ п.4) The same character is still on this map and its final save is not acknowledged
		// yet. The char-server read this data BEFORE that save (the save-ack would otherwise have arrived
		// first on this connection), so it is stale: applying it now or later would roll the character back,
		// which is what this early return protects against. But the new client must not be left waiting
		// for data that never comes (the login loop of ТЗ Причина 2): a waiting client gets code 8 at once,
		// one that has not connected yet gets it on arrival (retry marker). It logs in again and gets
		// fresh data once the old session is saved.
		if (waiting && node->login_id1 == login_id1) {
			ShowWarning("[DCMETRIC] authok_retry: aid=%d cid=%d still online here, data is stale -> waiting client gets code 8\n",
				account_id, status->char_id);
			clif_authfail_fd(node->sd->fd, 8);
			chrif_auth_node_remove(account_id);
			return;
		}
		if (waiting) // a client of another login is waiting: the account has moved on, refuse it (ТЗ п.3)
			pc_authfail(node->sd);
		ShowWarning("[DCMETRIC] authok_retry: aid=%d cid=%d still online here, data is stale -> its client will get code 8\n",
			account_id, status->char_id);
		chrif_auth_node_remove(account_id);
		chrif_auth_mark_retry(account_id, login_id1);
		return;
	}

	if (node != NULL)
	{
		if (waiting) {
			if (node->login_id1 == login_id1)
			{	//Auth Ok
				pc_authok(node->sd, RFIFOL(fd, 16), RFIFOL(fd, 12), status);
				chrif_auth_node_remove(account_id);
				return;
			}
			// [auth-queue] (ТЗ п.3) The waiting client belongs to another (earlier) login: only it is refused,
			// the new data stays parked for its own client. The char-server is not told "offline": the
			// account is logging in with this new data.
			ShowWarning("[DCMETRIC] authok_other_login: aid=%d waiting client lid1 %d, data lid1 %d -> waiting client refused, data kept\n",
				account_id, node->login_id1, login_id1);
			pc_authfail(node->sd);
		} else if (node->sd) {
			// [auth-queue] (ТЗ п.2/3) The connection this node waited for is gone or its fd now belongs to
			// someone else: nobody is refused, the data is kept for its client.
			ShowWarning("[DCMETRIC] authok_stale: aid=%d waiting connection fd=%d is gone -> node replaced, data kept\n",
				account_id, node->fd);
		} else if (node->char_dat) {
			// [auth-queue] (ТЗ п.3) Older parked data whose client never came: the newest data wins.
			ShowWarning("[DCMETRIC] authok_replace: aid=%d older parked data (lid1 %d) replaced by new (lid1 %d)\n",
				account_id, node->login_id1, login_id1);
		}
		chrif_auth_node_remove(account_id);
	}
	// Awaiting for client to connect.
	chrif_auth_park(fd);
}

// How long (ms) a pending map-entry auth node may live before it is purged. The stock 30s is too
// tight under a RECONNECT STORM: every map-server restart/deploy drops all online players at once,
// they stampede char-select, and the tail of that flood needs longer than 30s to actually connect
// to the map and complete wanttoconnection -> their still-valid auth node gets purged -> "not authed"
// -> kick -> retry -> loop. Raised to 90s so a burst drains without false purges (a genuinely dead
// session just lingers a bit longer before cleanup, which is harmless). [S. 2026-07-18 prod DC]
#define AUTH_NODE_TTL_MS 90000

int auth_db_cleanup_sub(DBKey key,void *data,va_list ap)
{
	struct auth_node *node=(struct auth_node*)data;
	int *pending = va_arg(ap, int*);
	int *purged  = va_arg(ap, int*);

	if (pending) (*pending)++;

	if(DIFF_TICK(gettick(),node->node_created)>AUTH_NODE_TTL_MS) {
		// (C2) Only a node whose client never actually connected to the map (sd==NULL) is a truly
		// dead/stale request. A node with sd!=NULL means the client IS here and still finishing
		// map-entry load; purging it would kick a player who is genuinely connecting, so give those
		// a longer grace (3x TTL) before giving up. This keeps honest-but-slow logins in without
		// ever refusing anyone. [auth-resilience]
		// [auth-queue] (ТЗ п.7) ...but only when that client is verifiably still connected (fd + sd +
		// auth_seq): sd!=NULL alone also matched dead sessions, whose nodes then blocked the account
		// for 270 s instead of 90 s.
		if (chrif_auth_node_alive(node) && DIFF_TICK(gettick(),node->node_created) <= AUTH_NODE_TTL_MS*3)
			return 0;
		ShowNotice("Character (aid: %d) not authed within %d seconds of character select!\n",
			node->account_id, AUTH_NODE_TTL_MS/1000);
		if (node->char_dat)
			aFree(node->char_dat);
		db_remove(auth_db, key);
		if (purged) (*purged)++;
		return 1;
	}
	return 0;
}

int auth_db_cleanup(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int pending = 0, purged = 0;
	auth_db->foreach(auth_db, auth_db_cleanup_sub, &pending, &purged);
	// (E) Observability: surface the pending map-entry auth-queue depth so a login storm is visible
	// BEFORE it forces a manual reboot. Escalate to a WARNING at the high-water mark (impossible to
	// miss), a quieter INFO for the normal non-trivial case, silence when idle. [auth-resilience]
	if (pending >= 50)
		ShowWarning("Auth queue HIGH: %d pending map-entry node(s) (%d purged this sweep) - possible login storm building.\n", pending, purged);
	else if (purged > 0 || pending >= 20)
		ShowInfo("Auth queue: %d pending map-entry node(s), %d purged this sweep.\n", pending, purged);
	return 0;
}


/*==========================================
 *
 *------------------------------------------*/
int chrif_charselectreq(struct map_session_data* sd, uint32 s_ip)
{
	nullpo_retr(-1, sd);

	if( !sd || !sd->bl.id || !sd->login_id1 )
		return -1;
	chrif_check(-1);

	WFIFOHEAD(chrif_fd(),18);
	WFIFOW(chrif_fd(), 0) = 0x2b02;
	WFIFOL(chrif_fd(), 2) = sd->bl.id;
	WFIFOL(chrif_fd(), 6) = sd->login_id1;
	WFIFOL(chrif_fd(),10) = sd->login_id2;
	WFIFOL(chrif_fd(),14) = htonl(s_ip);
	WFIFOSET(chrif_fd(),18);

	return 0;
}

/*==========================================
 * L
 *------------------------------------------*/
int chrif_searchcharid(int char_id)
{
	if( !char_id )
		return -1;
	chrif_check(-1);

	WFIFOHEAD(chrif_fd(),6);
	WFIFOW(chrif_fd(),0) = 0x2b08;
	WFIFOL(chrif_fd(),2) = char_id;
	WFIFOSET(chrif_fd(),6);

	return 0;
}

/*==========================================
 * GMv
 *------------------------------------------*/
int chrif_changegm(int id, const char *pass, int len)
{
	if (battle_config.etc_log)
		ShowInfo("chrif_changegm: account: %d, password: '%s'.\n", id, pass);

	chrif_check(-1);

	WFIFOHEAD(chrif_fd(), len + 8);
	WFIFOW(chrif_fd(),0) = 0x2b0a;
	WFIFOW(chrif_fd(),2) = len + 8;
	WFIFOL(chrif_fd(),4) = id;
	memcpy(WFIFOP(chrif_fd(),8), pass, len);
	WFIFOSET(chrif_fd(), len + 8);

	return 0;
}

/*==========================================
 * Change Email
 *------------------------------------------*/
int chrif_changeemail(int id, const char *actual_email, const char *new_email)
{
	if (battle_config.etc_log)
		ShowInfo("chrif_changeemail: account: %d, actual_email: '%s', new_email: '%s'.\n", id, actual_email, new_email);

	chrif_check(-1);

	WFIFOHEAD(chrif_fd(),86);
	WFIFOW(chrif_fd(),0) = 0x2b0c;
	WFIFOL(chrif_fd(),2) = id;
	memcpy(WFIFOP(chrif_fd(),6), actual_email, 40);
	memcpy(WFIFOP(chrif_fd(),46), new_email, 40);
	WFIFOSET(chrif_fd(),86);

	return 0;
}

/*==========================================
 * Send message to char-server with a character name to do some operations (by Yor)
 * Used to ask Char-server about a character name to have the account number to modify account file in login-server.
 * type of operation:
 *   1: block
 *   2: ban
 *   3: unblock
 *   4: unban
 *   5: changesex
 *------------------------------------------*/
int chrif_char_ask_name(int id, char * character_name, short operation_type, int year, int month, int day, int hour, int minute, int second)
{
	chrif_check(-1);

	WFIFOHEAD(chrif_fd(), 44);
	WFIFOW(chrif_fd(), 0) = 0x2b0e;
	WFIFOL(chrif_fd(), 2) = id; // account_id of who ask (for answer) -1 if nobody
	memcpy(WFIFOP(chrif_fd(),6), character_name, NAME_LENGTH);
	WFIFOW(chrif_fd(), 30) = operation_type; // type of operation
	if (operation_type == 2) {
		WFIFOW(chrif_fd(), 32) = year;
		WFIFOW(chrif_fd(), 34) = month;
		WFIFOW(chrif_fd(), 36) = day;
		WFIFOW(chrif_fd(), 38) = hour;
		WFIFOW(chrif_fd(), 40) = minute;
		WFIFOW(chrif_fd(), 42) = second;
	}
//	ShowInfo("chrif : sent 0x2b0e\n");
	WFIFOSET(chrif_fd(),44);

	return 0;
}

/*==========================================
 * v
 *------------------------------------------*/
int chrif_changesex(int id, int sex)
{
	chrif_check(-1);

	WFIFOHEAD(chrif_fd(),9);
	WFIFOW(chrif_fd(),0) = 0x2b11;
	WFIFOW(chrif_fd(),2) = 9;
	WFIFOL(chrif_fd(),4) = id;
	WFIFOB(chrif_fd(),8) = sex;
	WFIFOSET(chrif_fd(),9);
	return 0;
}

/*==========================================
 * R 2b0f <accid>.l <name>.24B <type>.w <answer>.w
 * Reply to chrif_char_ask_name() (request to do some character operation)
 * type of operation:
 *   1: block, 2: ban, 3: unblock, 4: unban, 5: changesex
 * type of answer:
 *   0: login-server request done
 *   1: player not found
 *   2: gm level too low
 *   3: login-server offline
 *------------------------------------------*/
int chrif_char_ask_name_answer(int fd)
{
	struct map_session_data* sd;
	char* action;
	char output[256];
	int acc = RFIFOL(fd,2); // account_id of who has asked (-1 if nobody)
	char* player_name = (char*)RFIFOP(fd,6);
	uint16 type;
	uint16 answer;

	type = RFIFOW(fd,30);
	answer = RFIFOW(fd,32);

	sd = map_id2sd(acc);
	if (acc < 0 || sd == NULL) {
		ShowError("chrif_char_ask_name_answer failed - player not online.\n");
		return 0;
	}

	switch(type)
	{
	case 1: action = "block"; break;
	case 2: action = "ban"; break;
	case 3: action = "unblock"; break;
	case 4: action = "unban"; break;
	case 5: action = "change the sex of"; break;
	default: action = "???"; break;
	}

	switch(answer)
	{
	case 0: sprintf(output, "Login-server has been asked to %s the player '%20s'.", action, player_name); break;
	case 1: sprintf(output, "The player '%20s' doesn't exist.", player_name); break;
	case 2: sprintf(output, "Your GM level don't authorise you to %s the player '%20s'.", action, player_name); break;
	case 3: sprintf(output, "Login-server is offline. Impossible to %s the player '%20s'.", action, player_name); break;
	default: output[0] = '\0'; break;
	}

	clif_displaymessage(sd->fd, output);
	return 0;
}

/*==========================================
 * End of GM change (@GM) (modified by Yor)
 *------------------------------------------*/
int chrif_changedgm(int fd)
{
	int acc, level;
	struct map_session_data *sd = NULL;

	acc = RFIFOL(fd,2);
	level = RFIFOL(fd,6);

	sd = map_id2sd(acc);

	if (battle_config.etc_log)
		ShowNotice("chrif_changedgm: account: %d, GM level 0 -> %d.\n", acc, level);
	if (sd != NULL) {
		if (level > 0)
			clif_displaymessage(sd->fd, "GM modification success.");
		else
			clif_displaymessage(sd->fd, "Failure of GM modification.");
	}

	return 0;
}

/*==========================================
 * I (modified by Yor)
 *------------------------------------------*/
int chrif_changedsex(int fd)
{
	int acc, sex, i;
	struct map_session_data *sd;

	acc = RFIFOL(fd,2);
	sex = RFIFOL(fd,6);
	if (battle_config.etc_log)
		ShowNotice("chrif_changedsex %d.\n", acc);
	sd = map_id2sd(acc);
	if (acc > 0) {
		if (sd != NULL && sd->status.sex != sex) {
			sd->status.sex = !sd->status.sex;

			// to avoid any problem with equipment and invalid sex, equipment is unequiped.
			for (i = 0; i < EQI_MAX; i++) {
				if (sd->equip_index[i] >= 0)
					pc_unequipitem((struct map_session_data*)sd, sd->equip_index[i], 2);
			}
			// reset skill of some job
			if ((sd->class_&MAPID_UPPERMASK) == MAPID_BARDDANCER) {
				// remove specifical skills of Bard classes 
				for(i = 315; i <= 322; i++) {
					if (sd->status.skill[i].id > 0 && !sd->status.skill[i].flag) {
						if (sd->status.skill_point > USHRT_MAX - sd->status.skill[i].lv)
							sd->status.skill_point = USHRT_MAX;
						else
							sd->status.skill_point += sd->status.skill[i].lv;
						sd->status.skill[i].id = 0;
						sd->status.skill[i].lv = 0;
					}
				}
				// remove specifical skills of Dancer classes 
				for(i = 323; i <= 330; i++) {
					if (sd->status.skill[i].id > 0 && !sd->status.skill[i].flag) {
						if (sd->status.skill_point > USHRT_MAX - sd->status.skill[i].lv)
							sd->status.skill_point = USHRT_MAX;
						else
							sd->status.skill_point += sd->status.skill[i].lv;
						sd->status.skill[i].id = 0;
						sd->status.skill[i].lv = 0;
					}
				}
				clif_updatestatus(sd, SP_SKILLPOINT);
				// change job if necessary
				if (sd->status.sex) //Changed from Dancer
					sd->status.class_ -= 1;
				else	//Changed from Bard
					sd->status.class_ += 1;
				//sd->class_ needs not be updated as both Dancer/Bard are the same.
			}
			// save character
			//chrif_save(sd,1); Character will be saved on session closed -> map_quit
			sd->login_id1++; // change identify, because if player come back in char within the 5 seconds, he can change its characters
			                 // do same modify in login-server for the account, but no in char-server (it ask again login_id1 to login, and don't remember it)
			clif_displaymessage(sd->fd, "Your sex has been changed (need disconnection by the server)...");
			socket_set_disconnect_reason(sd->fd, SDC_ACCOUNT_CHANGE); // [dc-log] (ТЗ п.11)
			clif_setwaitclose(sd->fd); // forced to disconnect for the change
		}
	} else {
		if (sd != NULL) {
			ShowError("chrif_changedsex failed.\n");
		}
	}

	return 0;
}

/*==========================================
 * v
 *------------------------------------------*/
int chrif_divorce(int char_id, int partner_id)
{
	struct map_session_data* sd;
	int i;

	if (!char_id || !partner_id || (sd = map_charid2sd(partner_id)) == NULL || sd->status.partner_id != char_id)
		return 0;

	//(L)
	sd->status.partner_id = 0;

	//wD
	for(i = 0; i < MAX_INVENTORY; i++)
		if (sd->status.inventory[i].nameid == WEDDING_RING_M || sd->status.inventory[i].nameid == WEDDING_RING_F)
			pc_delitem(sd, i, 1, 0);

	return 0;
}

/*==========================================
 * Disconnection of a player (account has been deleted in login-server) by [Yor]
 *------------------------------------------*/
int chrif_accountdeletion(int fd)
{
	int acc;
	struct map_session_data *sd;

	acc = RFIFOL(fd,2);
	if (battle_config.etc_log)
		ShowNotice("chrif_accountdeletion %d.\n", acc);
	sd = map_id2sd(acc);
	if (acc > 0) {
		if (sd != NULL) {
			sd->login_id1++; // change identify, because if player come back in char within the 5 seconds, he can change its characters
			clif_displaymessage(sd->fd, "Your account has been deleted (disconnection)...");
			socket_set_disconnect_reason(sd->fd, SDC_ACCOUNT_CHANGE); // [dc-log] (ТЗ п.11)
			clif_setwaitclose(sd->fd); // forced to disconnect for the change
		}
	} else {
		if (sd != NULL)
			ShowError("chrif_accountdeletion failed - player not online.\n");
	}

	return 0;
}

/*==========================================
 * Disconnection of a player (account has been banned of has a status, from login-server) by [Yor]
 *------------------------------------------*/
int chrif_accountban(int fd)
{
	int acc;
	struct map_session_data *sd;

	acc = RFIFOL(fd,2);
	if (battle_config.etc_log)
		ShowNotice("chrif_accountban %d.\n", acc);
	sd = map_id2sd(acc);

	if (acc < 0 || sd == NULL) {
		ShowError("chrif_accountban failed - player not online.\n");
		return 0;
	}

	sd->login_id1++; // change identify, because if player come back in char within the 5 seconds, he can change its characters
	if (RFIFOB(fd,6) == 0) // 0: change of statut, 1: ban
	{
		switch (RFIFOL(fd,7)) { // status or final date of a banishment
		case 1: clif_displaymessage(sd->fd, "Your account has 'Unregistered'."); break;
		case 2: clif_displaymessage(sd->fd, "Your account has an 'Incorrect Password'..."); break;
		case 3: clif_displaymessage(sd->fd, "Your account has expired."); break;
		case 4: clif_displaymessage(sd->fd, "Your account has been rejected from server."); break;
		case 5: clif_displaymessage(sd->fd, "Your account has been blocked by the GM Team."); break;
		case 6: clif_displaymessage(sd->fd, "Your Game's EXE file is not the latest version."); break;
		case 7: clif_displaymessage(sd->fd, "Your account has been prohibited to log in."); break;
		case 8: clif_displaymessage(sd->fd, "Server is jammed due to over populated."); break;
		case 9: clif_displaymessage(sd->fd, "Your account has not more authorised."); break;
		case 100: clif_displaymessage(sd->fd, "Your account has been totally erased."); break;
		default:  clif_displaymessage(sd->fd, "Your account has not more authorised."); break;
		}
	}
	else if (RFIFOB(fd,6) == 1) // 0: change of statut, 1: ban
	{
		time_t timestamp;
		char tmpstr[2048];
		timestamp = (time_t)RFIFOL(fd,7); // status or final date of a banishment
		strcpy(tmpstr, "Your account has been banished until ");
		strftime(tmpstr + strlen(tmpstr), 24, "%d-%m-%Y %H:%M:%S", localtime(&timestamp));
		clif_displaymessage(sd->fd, tmpstr);
	}

	// [dc-log] (ТЗ п.11) 1 = ban, 0 = account status change
	socket_set_disconnect_reason(sd->fd, RFIFOB(fd,6) == 1 ? SDC_BAN : SDC_ACCOUNT_CHANGE);
	clif_setwaitclose(sd->fd); // forced to disconnect for the change
	return 0;
}

//Disconnect the player out of the game, simple packet
//packet.w AID.L WHY.B 2+4+1 = 7byte
int chrif_disconnectplayer(int fd)
{
	struct map_session_data* sd;

	sd = map_id2sd(RFIFOL(fd, 2));
	if(sd == NULL)
		return -1;

	if (!sd->fd)
	{	//No connection
		if (sd->state.autotrade)
			map_quit(sd); //Remove it.
		//Else we don't remove it because the char should have a timer to remove the player because it force-quit before,
		//and we don't want them kicking their previous instance before the 10 secs penalty time passes. [Skotlex]
		return 0;
	}

	// [xms] Cross-server transfer race guard. On a rapid map<->map (cross-server) hop the char-server
	// resolves by account_id (map_id2sd above) and can emit an ENVIRONMENTAL kick meant for the STALE
	// old-server session that instead lands on the FRESHLY-arrived session -> the just-connected player
	// is killed ~0s after entering the new map (S.: "дисконнект просто на переходе между локациями",
	// client sees an orderly FIN with no kick packet, last packet 0x00b0). The racy kicks are reason 1
	// (server-closed, from set_all_offline when the OLD map-server drops), 2 (someone-else-logged-in dupe,
	// set_char_online / login re-auth) and 3 (overpopulated) -- none should kill a session that connected
	// <4s ago via a legit transfer. GM kick (5) and time-expired (4) always pass. auth_tick is the connect
	// tick and is never bumped by actions, so an actively-playing victim of a REAL dupe (auth_tick old) is
	// still kicked. Previously only reason 2 was guarded, so a racy reason-1 slipped through.
	{
		const int why = RFIFOB(fd, 6);
		const unsigned int age = DIFF_TICK32(gettick(), sd->auth_tick);
		// Skip the kick if this looks like a cross-server transfer race (reason 1/2/3 within 4s of auth).
		if ((why == 1 || why == 2 || why == 3) && age < 4000) {
			// [DCMETRIC] ТЗ Причина 1/3: a char-server kick (server-closed / dupe / overpop) landed on a
			// session that authed <4s ago = almost certainly a transfer/relogin race hitting the WRONG
			// (fresh) session. We suppress it here; count the saves so we can see how often it fires.
			ShowWarning("[DCMETRIC] kick_suppressed: aid=%d reason=%d age=%ums (<4s transfer race) -> kick NOT delivered\n",
				sd->status.account_id, why, age);
			return 0;
		}
	}

	// [DCMETRIC] ТЗ Причина 1/3: a char-server kick that WE DO deliver. reason 2 = "someone else logged in"
	// (dual-session guard), reason 1 = server-closed, 3 = overpop. age = ms since this session authed; a
	// small age on a reason 1/2/3 that slipped past the 4s guard is still suspect. Logged to attribute DCs.
	{
		const int why = RFIFOB(fd, 6);
		const unsigned int age = DIFF_TICK32(gettick(), sd->auth_tick);
		ShowInfo("[DCMETRIC] kick_delivered: aid=%d cid=%d reason=%d age=%ums\n",
			sd->status.account_id, sd->status.char_id, why, age);
	}

	switch(RFIFOB(fd, 6))
	{
		case 1: clif_authfail_fd(sd->fd, 1); break; //server closed
		case 2: clif_authfail_fd(sd->fd, 2); break; //someone else logged in
		case 3: clif_authfail_fd(sd->fd, 4); break; //server overpopulated
		case 4: clif_authfail_fd(sd->fd, 10); break; //out of available time paid for
		case 5: clif_authfail_fd(sd->fd, 15); break; //forced to dc by gm
	}
	return 0;
}

/*==========================================
 * Request to reload GM accounts and their levels: send to char-server by [Yor]
 *------------------------------------------*/
int chrif_reloadGMdb(void)
{
	chrif_check(-1);

	WFIFOHEAD(chrif_fd(),2);
	WFIFOW(chrif_fd(),0) = 0x2af7;
	WFIFOSET(chrif_fd(),2);

	return 0;
}

/*==========================================
 * Receiving GM accounts and their levels from char-server by [Yor]
 *------------------------------------------*/
int chrif_recvgmaccounts(int fd)
{
	int nAccounts = pc_read_gm_account(fd);
	ShowInfo("From login-server: receiving information of '"CL_WHITE"%d"CL_RESET"' GM accounts.\n", nAccounts);
	return 0;
}

/*==========================================
 * Request/Receive top 10 Fame character list
 *------------------------------------------*/

int chrif_updatefamelist(struct map_session_data* sd)
{
	char type;
	chrif_check(-1);

	switch(sd->class_ & MAPID_UPPERMASK)
	{
		case MAPID_BLACKSMITH: type = 1; break;
		case MAPID_ALCHEMIST:  type = 2; break;
		case MAPID_TAEKWON:    type = 3; break;
		default:
			return 0;
	}

	WFIFOHEAD(chrif_fd(), 11);
	WFIFOW(chrif_fd(),0) = 0x2b10;
	WFIFOL(chrif_fd(),2) = sd->status.char_id;
	WFIFOL(chrif_fd(),6) = sd->status.fame;
	WFIFOB(chrif_fd(),10) = type;
	WFIFOSET(chrif_fd(),11);

	return 0;
}

int chrif_buildfamelist(void)
{
	chrif_check(-1);

	WFIFOHEAD(chrif_fd(),2);
	WFIFOW(chrif_fd(),0) = 0x2b1a;
	WFIFOSET(chrif_fd(),2);

	return 0;
}

int chrif_recvfamelist(int fd)
{
	int num, size;
	int total = 0, len = 8;

	memset (smith_fame_list, 0, sizeof(smith_fame_list));
	memset (chemist_fame_list, 0, sizeof(chemist_fame_list));
	memset (taekwon_fame_list, 0, sizeof(taekwon_fame_list));

	size = RFIFOW(fd, 6); //Blacksmith block size
	for (num = 0; len < size && num < MAX_FAME_LIST; num++) {
		memcpy(&smith_fame_list[num], RFIFOP(fd,len), sizeof(struct fame_list));
 		len += sizeof(struct fame_list);
	}
	total += num;

	size = RFIFOW(fd, 4); //Alchemist block size
	for (num = 0; len < size && num < MAX_FAME_LIST; num++) {
		memcpy(&chemist_fame_list[num], RFIFOP(fd,len), sizeof(struct fame_list));
 		len += sizeof(struct fame_list);
	}
	total += num;

	size = RFIFOW(fd, 2); //Total packet length
	for (num = 0; len < size && num < MAX_FAME_LIST; num++) {
		memcpy(&taekwon_fame_list[num], RFIFOP(fd,len), sizeof(struct fame_list));
 		len += sizeof(struct fame_list);
	}
	total += num;

	ShowInfo("Received Fame List of '"CL_WHITE"%d"CL_RESET"' characters.\n", total);

	return 0;
}

int chrif_updatefamelist_ack(int fd)
{
	struct fame_list* list;
	uint8 index;
	switch (RFIFOB(fd,2))
	{
		case 1: list = smith_fame_list;   break;
		case 2: list = chemist_fame_list; break;
		case 3: list = taekwon_fame_list; break;
		default: return 0;
	}
	index = RFIFOB(fd, 3);
	if (index >= MAX_FAME_LIST)
		return 0;
	list[index].fame = RFIFOL(fd,4);
	return 1;
}

int chrif_save_scdata(struct map_session_data *sd)
{	//parses the sc_data of the player and sends it to the char-server for saving. [Skotlex]
#ifdef ENABLE_SC_SAVING
	int i, count=0;
	t_tick tick;
	struct status_change_data data;
	struct TimerData *timer;

	if (sd->state.finalsave) //Character was already saved?
		return -1;

	chrif_check(-1);
	tick = gettick();
	
	WFIFOHEAD(chrif_fd(), 14 + SC_MAX*sizeof(struct status_change_data));
	WFIFOW(chrif_fd(),0) = 0x2b1c;
	WFIFOL(chrif_fd(),4) = sd->status.account_id;
	WFIFOL(chrif_fd(),8) = sd->status.char_id;
	for (i = 0; i < SC_MAX; i++)
	{
		if (sd->sc.data[i].timer == -1)
			continue;
		timer = get_timer(sd->sc.data[i].timer);
		if (timer == NULL || timer->func != status_change_timer || DIFF_TICK(timer->tick,tick) < 0)
			continue;
		data.tick = DIFF_TICK32(timer->tick,tick); //Duration that is left before ending.
		data.type = i;
		data.val1 = sd->sc.data[i].val1;
		data.val2 = sd->sc.data[i].val2;
		data.val3 = sd->sc.data[i].val3;
		data.val4 = sd->sc.data[i].val4;
		memcpy(WFIFOP(chrif_fd(),14 +count*sizeof(struct status_change_data)),
			&data, sizeof(struct status_change_data));
		count++;
	}
	if (count == 0)
		return 0; //Nothing to save.
	WFIFOW(chrif_fd(),12) = count;
	WFIFOW(chrif_fd(),2) = 14 +count*sizeof(struct status_change_data); //Total packet size
	WFIFOSET(chrif_fd(),WFIFOW(chrif_fd(),2));
#endif
	return 0;
}

//Retrieve and load sc_data for a player. [Skotlex]
int chrif_load_scdata(int fd)
{
#ifdef ENABLE_SC_SAVING
	struct map_session_data *sd;
	struct status_change_data *data;
	int aid, cid, i, count;

	aid = RFIFOL(fd,4); //Player Account ID
	cid = RFIFOL(fd,8); //Player Char ID
	
	sd = map_id2sd_char(aid, cid); // [autotrade] a shop is under its own unit id
	if (!sd)
	{
		ShowError("chrif_load_scdata: Player of AID %d not found!\n", aid);
		return -1;
	}
	if (sd->status.char_id != cid)
	{
		ShowError("chrif_load_scdata: Receiving data for account %d, char id does not matches (%d != %d)!\n", aid, sd->status.char_id, cid);
		return -1;
	}
	// The character left while its sc_data was on the way (the last login before a shutdown): it is saved and only waits
	// for the save ack, so status_calc_pc here would allocate its autobonus scripts again and nothing would free them
	// (map-server_sql.leaks 23.12 03:01, pc.c:2099-2100).
	if (sd->state.waitingdisconnect || sd->state.finalsave)
		return 0;
	count = RFIFOW(fd,12); //sc_count
	for (i = 0; i < count; i++)
	{
		data = (struct status_change_data*)RFIFOP(fd,14 + i*sizeof(struct status_change_data));
		if (data->tick < 1)
		{	//Protection against invalid tick values. [Skotlex]
			ShowWarning("chrif_load_scdata: Received invalid duration (%d ms) for status change %d (character %s)\n", data->tick, data->type, sd->status.name);
			continue;
		}
		status_change_start(&sd->bl, data->type, 10000, data->val1, data->val2, data->val3, data->val4, data->tick, 15);
	}
	// [xms] rAthena-style pc_loaded gate. sc_data (0x2b1d) is the LAST async piece of a cross-server
	// arrival; the char-server now ALWAYS replies (even count==0) so this is a reliable completion
	// signal. Fold everything into battle_status synchronously, then either send the initial status
	// block now (if LoadEndAck already ran and deferred it) or let LoadEndAck send it (if it hasn't
	// run yet). Either way the client's FIRST stat block already carries buffs+equipment -> no
	// buff-less short block flickers on a cross-server transition, server is authoritative, no client
	// settle-window needed. status_calc_pc(sd,1): first=1 (NOT 0) bypasses the status.c:1704 guard
	// (sc_data can arrive before state.auth is set) and runs the FULL recompute (equip bonus scripts +
	// all loaded SCs). [S. 2026-07-18]
	status_calc_pc(sd, 1);
	sd->state.scdata_loaded = 1;
	if (sd->state.initstatus_deferred && sd->fd) {
		sd->state.initstatus_deferred = 0;
		clif_initialstatus(sd); // full, buffs+equip already folded
		clif_updatestatus(sd, SP_SPEED); // AGI/Quagmire change walk speed; not in clif_initialstatus
	}
#endif
	return 0;
}

/*==========================================
 * Send rates and motd to char server [Wizputer]
 *------------------------------------------*/
 int chrif_ragsrvinfo(int base_rate, int job_rate, int drop_rate)
{
	char buf[256];
	FILE *fp;
	int i;

	chrif_check(-1);

	WFIFOHEAD(chrif_fd(), sizeof(buf) + 10);
	WFIFOW(chrif_fd(),0) = 0x2b16;
	WFIFOW(chrif_fd(),2) = base_rate;
	WFIFOW(chrif_fd(),4) = job_rate;
	WFIFOW(chrif_fd(),6) = drop_rate;

	if ((fp = fopen(motd_txt, "r")) != NULL) {
		if (fgets(buf, sizeof(buf), fp) != NULL)
		{
			for(i = 0; buf[i]; i++) {
				if (buf[i] == '\r' || buf[i] == '\n') {
					buf[i] = 0;
					break;
				}
			}
			WFIFOW(chrif_fd(),8) = sizeof(buf) + 10;
			memcpy(WFIFOP(chrif_fd(),10), buf, sizeof(buf));
		}
		fclose(fp);
	} else {
		memset(buf, 0, sizeof(buf)); //No data found, send empty packets?
		WFIFOW(chrif_fd(),8) = sizeof(buf) + 10;
		memcpy(WFIFOP(chrif_fd(),10), buf, sizeof(buf));
	}
	WFIFOSET(chrif_fd(),WFIFOW(chrif_fd(),8));
	return 0;
}


/*=========================================
 * Tell char-server charcter disconnected [Wizputer]
 *-----------------------------------------*/
int chrif_char_offline(struct map_session_data *sd)
{
	chrif_check(-1);

	WFIFOHEAD(chrif_fd(),10);
	WFIFOW(chrif_fd(),0) = 0x2b17;
	WFIFOL(chrif_fd(),2) = sd->status.char_id;
	WFIFOL(chrif_fd(),6) = sd->bl.id; // [autotrade] a shop: AUTOTRADE_ID, not the account
	WFIFOSET(chrif_fd(),10);

	return 0;
}

/*=========================================
 * Tell char-server to reset all chars offline [Wizputer]
 *-----------------------------------------*/
// [finalsave] do_final: wait until the char-server has acknowledged (0x2b21) every final save. The shutdown
// used to send them all (~33 KB each) and exit at once: the acks it never read made the kernel reset the
// connection on exit, and every save still on its way was dropped -- at the 21.11 restart 64 of 281 players
// lost what they did since their last autosave. Reading the acks also leaves nothing unread for the close.
static int chrif_count_finalsave_sub(DBKey key, void* data, va_list ap)
{
	int* n = va_arg(ap, int*);
	if (((struct map_session_data*)data)->state.finalsave)
		(*n)++;
	return 0;
}

int chrif_parse(int fd);

void chrif_wait_final_saves(int timeout_ms)
{
	t_tick start = gettick_nocache();
	int left = 0, sent;
	struct pollfd pfd;

	map_foreachpc(chrif_count_finalsave_sub, &left);
	sent = left;
	while (left > 0 && char_fd > 0 && session[char_fd] != NULL && !session[char_fd]->eof &&
		DIFF_TICK(gettick_nocache(), start) < timeout_ms)
	{
		flush_fifo(char_fd);
		pfd.fd = char_fd;
		pfd.events = POLLIN;
		pfd.revents = 0;
		if (poll(&pfd, 1, 100) > 0) {
			session[char_fd]->func_recv(char_fd);
			chrif_parse(char_fd); // 0x2b21 -> chrif_save_ack -> map_quit_ack frees the character
			// Compact the read buffer as do_sockets does after every parse: without it the buffer only grows
			// (the char-server also sends auth data for players re-selecting a character meanwhile), and once
			// full, recv() asks for 0 bytes, gets 0 and that reads as "peer closed" -- the link fell ~30 s
			// into the 19.12 03:01 shutdown with 1 of 271 final-save acks still unread.
			if (session[char_fd] != NULL)
				RFIFOFLUSH(char_fd);
		}
		left = 0;
		map_foreachpc(chrif_count_finalsave_sub, &left);
	}
	if (sent > 0)
		ShowStatus("do_final: %d of %d final save(s) acknowledged by the char-server in %d ms%s\n", sent - left, sent,
			(int)DIFF_TICK(gettick_nocache(), start), left ? " -- THE REST MAY BE LOST" : "");
}

int chrif_flush_fifo(void)
{
	chrif_check(-1);

	set_nonblocking(char_fd, 0);
	flush_fifos();
	set_nonblocking(char_fd, 1);

	return 0;
}

/*=========================================
 * Tell char-server to reset all chars offline [Wizputer]
 *-----------------------------------------*/
int chrif_char_reset_offline(void)
{
	chrif_check(-1);

	WFIFOHEAD(chrif_fd(),2);
	WFIFOW(chrif_fd(),0) = 0x2b18;
	WFIFOSET(chrif_fd(),2);

	return 0;
}

/*=========================================
 * Tell char-server charcter is online [Wizputer]
 *-----------------------------------------*/

int chrif_char_online(struct map_session_data *sd)
{
	chrif_check(-1);

	WFIFOHEAD(chrif_fd(),10);
	WFIFOW(chrif_fd(),0) = 0x2b19;
	WFIFOL(chrif_fd(),2) = sd->status.char_id;
	WFIFOL(chrif_fd(),6) = sd->status.account_id;
	WFIFOSET(chrif_fd(),10);

	return 0;
}

int chrif_disconnect(int fd)
{
	if(fd == char_fd) {
		char_fd = 0;
		ShowWarning("Map Server disconnected from Char Server.\n\n");
		chrif_connected = 0;
		
	 	other_mapserver_count=0; //Reset counter. We receive ALL maps from all map-servers on reconnect.
		map_eraseallipport();

		//Attempt to reconnect in a second. [Skotlex]
		add_timer(gettick() + 1000, check_connect_char_server, 0, 0);
	}
	return 0;
}

void chrif_update_ip(int fd)
{
	uint32 new_ip;
	WFIFOHEAD(fd,6);
	new_ip = host2ip(char_ip_str);
	if (new_ip && new_ip != char_ip)
		char_ip = new_ip; //Update char_ip

	new_ip = clif_refresh_ip();
	if (!new_ip) return; //No change
	WFIFOW(fd,0) = 0x2736;
	WFIFOL(fd,2) = htonl(new_ip);
	WFIFOSET(fd,6);
}

/*==========================================
 *
 *------------------------------------------*/
int chrif_parse(int fd)
{
	int packet_len, cmd;

	// only process data from the char-server
	if (fd != char_fd)
	{
		ShowDebug("chrif_parse: Disconnecting invalid session #%d (is not the char-server)\n", fd);
		do_close(fd);
		return 0;
	}

	if (session[fd]->eof)
	{
		if (chrif_connected == 1)
			chrif_disconnect(fd);

		do_close(fd);
		return 0;
	}

	while (RFIFOREST(fd) >= 2)
	{
		cmd = RFIFOW(fd,0);
		if (cmd < 0x2af8 || cmd >= 0x2af8 + ARRAYLENGTH(packet_len_table) || packet_len_table[cmd-0x2af8] == 0)
		{
			int r = intif_parse(fd); // intifn

			if (r == 1) continue;	// intif
			if (r == 2) return 0;	// intifAf[^

			set_eof(fd);
			ShowWarning("chrif_parse: session #%d, intif_parse failed -> disconnected.\n", fd);
			return 0;
		}

		packet_len = packet_len_table[cmd-0x2af8];
		if (packet_len == -1)
		{ // dynamic-length packet, second WORD holds the length
			if (RFIFOREST(fd) < 4)
				return 0;
			packet_len = RFIFOW(fd,2);
		}

		if ((int)RFIFOREST(fd) < packet_len)
			return 0;

		//ShowDebug("Received packet 0x%4x (%d bytes) from char-server (connection %d)\n", RFIFOW(fd,0), packet_len, fd);

		switch(cmd)
		{
		case 0x2af9: chrif_connectack(fd); break;
		case 0x2afb: chrif_sendmapack(fd); break;
		case 0x2afd: chrif_authok(fd); break;
		case 0x2b00: map_setusers(fd); break;
		case 0x2b03: clif_charselectok(RFIFOL(fd,2)); break;
		case 0x2b04: chrif_recvmap(fd); break;
		case 0x2b06: chrif_changemapserverack(RFIFOL(fd,2), RFIFOL(fd,6), RFIFOL(fd,10), RFIFOL(fd,14), RFIFOW(fd,18), RFIFOW(fd,20), RFIFOW(fd,22), RFIFOL(fd,24), RFIFOW(fd,28)); break;
		case 0x2b07: clif_updatemaxid(RFIFOL(fd,2), RFIFOL(fd,6)); break;
		case 0x2b09: map_addchariddb(RFIFOL(fd,2), (char*)RFIFOP(fd,6)); break;
		case 0x2b0b: chrif_changedgm(fd); break;
		case 0x2b0d: chrif_changedsex(fd); break;
		case 0x2b0f: chrif_char_ask_name_answer(fd); break;
		case 0x2b12: chrif_divorce(RFIFOL(fd,2), RFIFOL(fd,6)); break;
		case 0x2b13: chrif_accountdeletion(fd); break;
		case 0x2b14: chrif_accountban(fd); break;
		case 0x2b15: chrif_recvgmaccounts(fd); break;
		case 0x2b1b: chrif_recvfamelist(fd); break;
		case 0x2b1d: chrif_load_scdata(fd); break;
		case 0x2b1e: chrif_update_ip(fd); break;
		case 0x2b1f: chrif_disconnectplayer(fd); break;
		case 0x2b20: chrif_removemap(fd); break;
		case 0x2b21: chrif_save_ack(fd); break;
		case 0x2b22: chrif_updatefamelist_ack(fd); break;
		case 0x2b24: pc_playlimit_setdate((int)RFIFOL(fd,2)); break; // [playlimit] the current day
		case 0x2b26: autotrade_restore_ack(fd); break; // [autotrade] a kept shop's character
		default:
			if (battle_config.error_log)
				ShowError("chrif_parse : unknown packet (session #%d): 0x%x. Disconnecting.\n", fd, cmd);
			set_eof(fd);
			return 0;
		}
		if (fd == char_fd) //There's the slight chance we lost the connection during parse, in which case this would segfault if not checked [Skotlex]
			RFIFOSKIP(fd, packet_len);
	}

	return 0;
}

int send_usercount_tochar(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int count;
	static int last_count = 0;

	struct map_session_data **all_sd;
	int i;

	chrif_check(-1);
	
	all_sd = map_getallusers(&count);
	for (i = 0; i < count; i++) // [autotrade] shops are not online players
		if (all_sd[i]->state.autotrade)
			count--;
	
	if (count == last_count) //No need to waste packets.
		return 0;
	last_count = count;

	WFIFOHEAD(chrif_fd(),4);
	WFIFOW(chrif_fd(),0) = 0x2afe;
	WFIFOW(chrif_fd(),2) = count;
	WFIFOSET(chrif_fd(),4);
	return 0;
}

/*==========================================
 * timer
 * mapIqNCAglcharI
 *------------------------------------------*/
// [autotrade] 0x2b25 <account id>.L <char id>.L <sex>.B: load a kept autotrade shop's character without a login.
// [playlimit] 0x2b29 <account id>.L <seconds>.L: the account keeps coming back after its play-limit kick; the
// char-server passes it to the login-server, which refuses the account for that long (in memory).
int chrif_playlimit_block(int account_id, int seconds)
{
	chrif_check(-1);
	WFIFOHEAD(chrif_fd(), 10);
	WFIFOW(chrif_fd(),0) = 0x2b29;
	WFIFOL(chrif_fd(),2) = account_id;
	WFIFOL(chrif_fd(),6) = seconds;
	WFIFOSET(chrif_fd(), 10);
	return 0;
}

int chrif_autotrade_load(int account_id, int char_id, int sex)
{
	chrif_check(-1);
	WFIFOHEAD(chrif_fd(), 11);
	WFIFOW(chrif_fd(),0) = 0x2b25;
	WFIFOL(chrif_fd(),2) = account_id;
	WFIFOL(chrif_fd(),6) = char_id;
	WFIFOB(chrif_fd(),10) = sex;
	WFIFOSET(chrif_fd(), 11);
	return 0;
}

// [autotrade] 0x2b27 <account id>.L <char id>.L: the character is an autotrader now. The char-server keeps it
// taken (its owner logging in removes the shop first) but not online (char.online, its counts, the login-server).
int chrif_autotrade_notonline(struct map_session_data* sd)
{
	chrif_check(-1);
	WFIFOHEAD(chrif_fd(), 10);
	WFIFOW(chrif_fd(),0) = 0x2b27;
	WFIFOL(chrif_fd(),2) = sd->bl.id; // AUTOTRADE_ID
	WFIFOL(chrif_fd(),6) = sd->status.char_id;
	WFIFOSET(chrif_fd(), 10);
	return 0;
}

// [onlinestat] 0x2b28 <account id>.L <char id>.L <minutes>.L <kind>.B: minutes paid for play time (kind 0 =
// @buyplaytime, 1 = @autopay), for the char-server's online statistics.
int chrif_onlinestat_paid(struct map_session_data* sd, int minutes, int kind)
{
	chrif_check(-1);
	WFIFOHEAD(chrif_fd(), 15);
	WFIFOW(chrif_fd(),0) = 0x2b28;
	WFIFOL(chrif_fd(),2) = sd->status.account_id;
	WFIFOL(chrif_fd(),6) = sd->status.char_id;
	WFIFOL(chrif_fd(),10) = minutes;
	WFIFOB(chrif_fd(),14) = kind;
	WFIFOSET(chrif_fd(), 15);
	return 0;
}

int send_users_tochar(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int count, users, i = 0;
	struct map_session_data **all_sd;

	chrif_check(-1);

	// The length of a packet has 16 bits: the list goes in pieces, 0x8000 in the count = more of the same list.
	all_sd = map_getallusers(&count);
	do {
		int more = i > 0 ? 0x8000 : 0;
		WFIFOHEAD(chrif_fd(), 6+8*USERS_PER_PACKET);
		WFIFOW(chrif_fd(),0) = 0x2aff;
		for (users = 0; i < count && users < USERS_PER_PACKET; i++, users++) {
			WFIFOL(chrif_fd(),6+8*users) = all_sd[i]->bl.id; // [autotrade] a shop: AUTOTRADE_ID, not the account
			WFIFOL(chrif_fd(),6+8*users+4) = all_sd[i]->status.char_id;
		}
		WFIFOW(chrif_fd(),2) = 6 + 8 * users;
		WFIFOW(chrif_fd(),4) = users | more;
		WFIFOSET(chrif_fd(),6+8*users);
	} while (i < count);

	return 0;
}

/*==========================================
 * timer
 * charImFAx
 *------------------------------------------*/
int check_connect_char_server(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	static int displayed = 0;
	if (char_fd <= 0 || session[char_fd] == NULL)
	{
		if (!displayed)
		{
			ShowStatus("Attempting to connect to Char Server. Please wait.\n");
			displayed = 1;
		}

		chrif_state = 0;
		char_fd = make_connection(char_ip, char_port);
		if (char_fd == -1)
		{	//Attempt to connect later. [Skotlex]
			char_fd = 0;
			return 0;
		}

		session[char_fd]->func_parse = chrif_parse;
		realloc_fifo(char_fd, FIFOSIZE_SERVERLINK, FIFOSIZE_SERVERLINK);

		chrif_connect(char_fd);
		chrif_connected = (chrif_state == 2);
		srvinfo = 0;
	} else {
		if (srvinfo == 0) {
			chrif_ragsrvinfo(battle_config.base_exp_rate, battle_config.job_exp_rate, battle_config.item_rate_common);
			srvinfo = 1;
		}
	}
	if (chrif_isconnected()) displayed = 0;
	return 0;
}

int auth_db_final(DBKey k,void *d,va_list ap)
{
	struct auth_node *node=(struct auth_node*)d;
	if (node->char_dat)
		aFree(node->char_dat);
	return 0;
}

/*==========================================
 * I
 *------------------------------------------*/
int do_final_chrif(void)
{
	if (char_fd > 0)
		do_close(char_fd);
	auth_db->destroy(auth_db, auth_db_final);
	return 0;
}

/*==========================================
 *
 *------------------------------------------*/
int do_init_chrif(void)
{
	add_timer_func_list(check_connect_char_server, "check_connect_char_server");
	add_timer_func_list(send_usercount_tochar, "send_usercount_tochar");
	add_timer_func_list(send_users_tochar, "send_users_tochar");
	add_timer_func_list(auth_db_cleanup, "auth_db_cleanup");

	add_timer_interval(gettick() + 1000, check_connect_char_server, 0, 0, 10 * 1000);
	add_timer_interval(gettick() + 1000, send_users_tochar, 0, 0, CHECK_INTERVAL);
	add_timer_interval(gettick() + 1000, send_usercount_tochar, 0, 0, UPDATE_INTERVAL);
	add_timer_interval(gettick() + 1000, auth_db_cleanup, 0, 0, 30 * 1000);

	auth_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_RELEASE_DATA,sizeof(int));

	return 0;
}
