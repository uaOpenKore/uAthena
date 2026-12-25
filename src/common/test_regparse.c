// Tests of regparse.h: gcc -Wall -Wextra -fsanitize=address,undefined -o /tmp/t src/common/test_regparse.c && /tmp/t
#include <stdio.h>
#include <stdlib.h>
#include "regparse.h"

static int failed = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failed++; } } while (0)

int main(void)
{
	char n[32], v[256];
	int p;
	{ // plain pairs, an empty value in the middle
		static const char d[] = "HEADaa\0" "1\0" "bb\0" "\0" "cc\0" "3";
		p = 4;
		CHECK(regparse_next(d, sizeof(d), &p, n, sizeof(n), v, sizeof(v)) && !strcmp(n, "aa") && !strcmp(v, "1"));
		CHECK(regparse_next(d, sizeof(d), &p, n, sizeof(n), v, sizeof(v)) && !strcmp(n, "bb") && !strcmp(v, ""));
		CHECK(regparse_next(d, sizeof(d), &p, n, sizeof(n), v, sizeof(v)) && !strcmp(n, "cc") && !strcmp(v, "3"));
		CHECK(!regparse_next(d, sizeof(d), &p, n, sizeof(n), v, sizeof(v)));
	}
	{ // no pairs at all; a name with no value; no NUL at the end (heap copy: ASan sees a read past it)
		char* h = (char*)malloc(6);
		p = 6; CHECK(!regparse_next(h, 6, &p, n, sizeof(n), v, sizeof(v)));
		memcpy(h, "abcdef", 6);
		p = 0; CHECK(!regparse_next(h, 6, &p, n, sizeof(n), v, sizeof(v)));
		memcpy(h, "ab\0cde", 6);
		p = 0; CHECK(regparse_next(h, 6, &p, n, sizeof(n), v, sizeof(v)) && !strcmp(n, "ab") && !strcmp(v, "cde"));
		CHECK(!regparse_next(h, 6, &p, n, sizeof(n), v, sizeof(v)));
		free(h);
	}
	{ // too long strings are cut, the next pair is still found
		char d[700]; int len = 0;
		memset(d + len, 'n', 40); len += 40; d[len++] = 0;
		memset(d + len, 'v', 300); len += 300; d[len++] = 0;
		memcpy(d + len, "x\0y", 4); len += 4;
		p = 0;
		CHECK(regparse_next(d, len, &p, n, sizeof(n), v, sizeof(v)) && strlen(n) == 31 && strlen(v) == 255);
		CHECK(regparse_next(d, len, &p, n, sizeof(n), v, sizeof(v)) && !strcmp(n, "x") && !strcmp(v, "y"));
	}
	printf(failed ? "%d FAILED\n" : "ALL OK\n", failed);
	return failed != 0;
}
