// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#ifndef _REGPARSE_H_
#define _REGPARSE_H_

#include <string.h>

// [regparse] The variables of a character / an account in the server packets 0x3004 and 0x2728: "name\0value\0"
// pairs up to the end of the packet. They were read with sscanf("%31c%n"): for an empty string it leaves the
// length of the string before, so every pair after an empty value was read from the wrong place.
// No I/O here (tests: test_regparse.c).

// One string of at most size-1 characters at *p of the packet; *p is moved behind its NUL. 0 = the packet is over.
static inline int regparse_str(const char* pkt, int len, int* p, char* out, size_t size)
{
	const char* end;
	int n, copy;
	if (*p < 0 || *p >= len)
		return 0;
	end = (const char*)memchr(pkt + *p, '\0', (size_t)(len - *p));
	n = end ? (int)(end - (pkt + *p)) : len - *p;
	copy = n < (int)size - 1 ? n : (int)size - 1;
	memcpy(out, pkt + *p, (size_t)copy);
	out[copy] = '\0';
	*p += n + 1;
	return 1;
}

// The next pair with a name. 0 = no more (a name without a value at the end is dropped).
static inline int regparse_next(const char* pkt, int len, int* p, char* name, size_t name_size, char* value, size_t value_size)
{
	while (regparse_str(pkt, len, p, name, name_size) && regparse_str(pkt, len, p, value, value_size))
		if (name[0] != '\0')
			return 1;
	return 0;
}

#endif /* _REGPARSE_H_ */
