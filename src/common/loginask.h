// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#ifndef _LOGINASK_H_
#define _LOGINASK_H_

// [loginask] The char-server's questions to the login-server "are these login ids good?" (0x2712). The answer (0x2713)
// names only the account, so it used to go to the first connection of that account, which need not be the one that
// asked. The login-server answers in the order it was asked over one connection: the oldest question for the account
// is the one the answer belongs to. No I/O here (tests: test_loginask.c).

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

// The question an answer for `account_id` belongs to: 1 and *out, or 0. Older questions of other accounts got no
// answer (this does not happen) and are dropped.
static inline int loginask_pop(struct loginask_queue* a, int account_id, struct loginask* out)
{
	while (a->n > 0) {
		*out = a->q[a->head];
		a->head = (a->head + 1) % LOGINASK_MAX;
		a->n--;
		if (out->account_id == account_id)
			return 1;
	}
	return 0;
}

#endif // _LOGINASK_H_
