#include <stdint.h>

#include "dnd.h"

#define DAY	1440u

struct ranges {
	unsigned n;
	uint16_t from[DND_RANGES], to[DND_RANGES];
};

static int minute(const char *s)
{
	unsigned h, m;

	for (int i = 0; i < 5; i++)
		if (i == 2 ? s[i] != ':' : s[i] < '0' || s[i] > '9')
			return -1;
	h = (s[0] - '0') * 10 + s[1] - '0';
	m = (s[3] - '0') * 10 + s[4] - '0';
	return h < 24 && m < 60 ? (int)(h * 60 + m) : -1;
}

static bool parse(const char *s, struct ranges *r)
{
	r->n = 0;
	while (*s) {
		int from = minute(s), to;

		if (r->n == DND_RANGES || from < 0 || s[5] != '-')
			return false;
		to = minute(s + 6);
		if (to < 0 || to == from)
			return false;
		r->from[r->n] = from;
		r->to[r->n++] = to;
		s += 11;
		if (*s == ',' && s[1])
			s++;
		else if (*s)
			return false;
	}
	return true;
}

static bool inside(const struct ranges *r, unsigned i, unsigned t)
{
	return r->from[i] < r->to[i] ? t >= r->from[i] && t < r->to[i] : t >= r->from[i] || t < r->to[i];
}

// Each pass leaves one range at its end; more passes than ranges: the ranges cover the day
static unsigned left(const struct ranges *r, unsigned t)
{
	unsigned total = 0;

	for (unsigned pass = 0; pass <= r->n; pass++) {
		unsigned i;

		for (i = 0; i < r->n && !inside(r, i, t); i++)
			;
		if (i == r->n)
			return total;
		total += (r->to[i] + DAY - t) % DAY;
		t = r->to[i];
	}
	return DAY;
}

bool dnd_valid(const char *s)
{
	struct ranges r;

	return parse(s, &r) && (!r.n || left(&r, r.from[0]) < DAY);
}

unsigned dnd_left(const char *s, unsigned now)
{
	struct ranges r;
	unsigned l;

	if (!parse(s, &r))
		return 0;
	l = left(&r, now % DAY);
	return l < DAY ? l : 0;
}
