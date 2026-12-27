// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

// [csnap] Saves that carry the whole state of a thing (S. 2026-12-27): the quest log, the achievements, a pet, a
// homunculus, a mercenary, the status changes of a character. They used to be written, and compared with the stored
// rows, on the game thread.
//
// csnap_save takes a copy and puts it on the save lane (char_save.h). The newest copy of a key stays here until it is
// in the DB: it is what a load gets meanwhile (csnap_newest, the newest function of the read kinds), and when its
// save fails it is written again every 10 s. So a load never waits for a save and never reads past one.
//
// A kind is the CREAD_* number of its reads (char_read.h).

#ifndef _CHAR_SNAP_H_
#define _CHAR_SNAP_H_

#include "char_read.h"
#include "char_save.h"

// SAVE LANE: make the rows of key equal to data; data NULL = delete them. 0 = ok. It is run again after a failure.
typedef int (*csnap_write_fn)(struct csql* c, int key, const void* data);

struct csnap_def {
	int save_key;		// CSAVE_KEY_*
	size_t size;		// of the data
	int of_char;		// 1: goes with the character (csnap_forget_char), 0: may change hands (a pet)
	csnap_write_fn write;
};

void csnap_register(int kind, const struct csnap_def* save, const struct cread_def* read);	// read->newest is filled in
void csnap_save(int kind, int key, int account_id, int char_id, const void* data);	// data NULL: delete it; a load finds zeroes
const void* csnap_newest(int kind, int key);
void csnap_forget(int kind, int key);	// the rows go away (or have gone): nothing here may bring them back
void csnap_forget_char(int char_id);
void csnap_final(void);	// the last try of what failed
void csnap_destroy(void);	// after csave_final: nothing comes back from the lane any more

#endif /* _CHAR_SNAP_H_ */
