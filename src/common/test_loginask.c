// gcc -Wall -o /tmp/test_loginask src/common/test_loginask.c && /tmp/test_loginask
#include <stdio.h>
#include "loginask.h"
static int bad;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
int main(void)
{
	static struct loginask_queue a;
	struct loginask r;
	int i;
	CHECK(!loginask_pop(&a, 1, &r));
	// two connections of one account: the answers go to them in the order they asked
	CHECK(loginask_push(&a, 12, 7, 100, 200)); CHECK(loginask_push(&a, 9, 7, 1, 2)); CHECK(loginask_push(&a, 5, 8, 3, 4));
	CHECK(loginask_pop(&a, 7, &r) && r.fd == 12 && r.login_id1 == 100 && r.login_id2 == 200);
	CHECK(loginask_pop(&a, 7, &r) && r.fd == 9);
	CHECK(loginask_pop(&a, 8, &r) && r.fd == 5);
	CHECK(!loginask_pop(&a, 8, &r));
	// full, wrap-around, clear
	for (i = 0; i < LOGINASK_MAX; i++) CHECK(loginask_push(&a, i, i + 1, 0, 0));
	CHECK(!loginask_push(&a, 1, 1, 0, 0));
	CHECK(loginask_pop(&a, 1, &r) && r.fd == 0);
	CHECK(loginask_push(&a, 77, 5000, 0, 0));
	CHECK(loginask_pop(&a, 5000, &r) && r.fd == 77 && a.n == 0);
	loginask_push(&a, 1, 1, 0, 0); loginask_clear(&a);
	CHECK(!loginask_pop(&a, 1, &r));
	printf(bad ? "%d FAILED\n" : "ALL OK\n", bad);
	return bad != 0;
}
