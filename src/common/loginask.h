// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#ifndef _LOGINASK_H_
#define _LOGINASK_H_

// [loginask] The char-server's questions to the login-server "are these login ids good?" (0x2712). The answer (0x2713)
// names only the account, so it used to go to the first connection of that account, which need not be the one that
// asked. The login-server answers the questions of one account in the order they were asked, but reads the accounts on
// several threads, so another account may be answered first: the oldest question for the account is the one the answer
// belongs to, and the questions of the others stay. No I/O here (tests: test_loginask.c).

#define LOGINASK_MAX 4096 // questions in flight; over that a login is refused, not queued

struct loginask { int fd, account_id, login_id1, login_id2; };
struct loginask_queue { struct loginask q[LOGINASK_MAX]; int head, n; };

// The login-server connection is gone: nothing asked over it will be answered.
static inline void loginask_clear(struct loginask_queue* a) { a->head = a->n = 0; }

// 1 = noted, 0 = full (do not ask).
static inline int loginask_push(struct loginask_queue* a, int fd, int account_id, int login_id1, int login_id2)
{
	struct loginask* e;
	if (a->n >= LOGINASK_MAX)
		return 0;
	e = &a->q[(a->head + a->n++) % LOGINASK_MAX];
	e->fd = fd; e->account_id = account_id; e->login_id1 = login_id1; e->login_id2 = login_id2;
	return 1;
}

// The question an answer for `account_id` belongs to (the oldest one): 1 and *out, or 0.
static inline int loginask_pop(struct loginask_queue* a, int account_id, struct loginask* out)
{
	int i;
	for (i = 0; i < a->n; i++) {
		if (a->q[(a->head + i) % LOGINASK_MAX].account_id != account_id)
			continue;
		*out = a->q[(a->head + i) % LOGINASK_MAX];
		for (; i > 0; i--) // the older ones move up by one, their order stays
			a->q[(a->head + i) % LOGINASK_MAX] = a->q[(a->head + i - 1) % LOGINASK_MAX];
		a->head = (a->head + 1) % LOGINASK_MAX;
		a->n--;
		return 1;
	}
	return 0;
}

#endif // _LOGINASK_H_
