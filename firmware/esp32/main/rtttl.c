#include <ctype.h>
#include <math.h>
#include <string.h>

#include "rtttl.h"

#define DEF_D		4
#define DEF_O		6
#define DEF_B		63
#define OCT_MIN		3
#define OCT_MAX		8
#define BPM_MIN		25
#define BPM_MAX		900
#define A4_HZ		440.0f
#define A4_INDEX	(4 * 12 + 9)

static const char *skip(const char *p)
{
	while (isspace((unsigned char)*p))
		p++;
	return p;
}

static bool number(const char **pp, unsigned *v)
{
	const char *p = *pp;

	if (!isdigit((unsigned char)*p))
		return false;
	for (*v = 0; isdigit((unsigned char)*p) && *v < 10000; p++)
		*v = *v * 10 + (*p - '0');
	*pp = p;
	return true;
}

static bool duration_valid(unsigned d)
{
	return d && d <= 32 && !(d & (d - 1));
}

// Returns the start of the notes, NULL if malformed
static const char *defaults(struct rtttl *r, const char *p)
{
	for (p = skip(p); *p != ':'; ) {
		char key = tolower((unsigned char)*p);
		unsigned v;

		if (!key)
			return NULL;
		p = skip(p + 1);
		if (*p != '=')
			return NULL;
		p = skip(p + 1);
		if (!number(&p, &v))
			return NULL;
		if (key == 'd' && duration_valid(v))
			r->d = v;
		else if (key == 'o' && v >= OCT_MIN && v <= OCT_MAX)
			r->o = v;
		else if (key == 'b' && v >= BPM_MIN && v <= BPM_MAX)
			r->b = v;
		else
			return NULL;
		p = skip(p);
		if (*p == ',')
			p = skip(p + 1);
		else if (*p != ':')
			return NULL;
	}
	return skip(p + 1);
}

bool rtttl_begin(struct rtttl *r, const char *s)
{
	const char *p = strchr(s, ':');

	r->d = DEF_D;
	r->o = DEF_O;
	r->b = DEF_B;
	r->p = p ? defaults(r, p + 1) : NULL;
	return r->p;
}

static int semitone(char c)
{
	static const char letters[] = "cdefgabh";
	static const int8_t semis[] = { 0, 2, 4, 5, 7, 9, 11, 11 };
	const char *l = strchr(letters, c);

	return c && l ? semis[l - letters] : -1;
}

int rtttl_next(struct rtttl *r, struct rtttl_note *n)
{
	const char *p = r->p;
	unsigned d = r->d, o = r->o;
	bool dot = false;
	int semi = 0;
	char c;
	float ms;

	if (!p || !*p)
		return 0;
	if (number(&p, &d) && !duration_valid(d))
		return -1;
	c = tolower((unsigned char)*p++);
	if (c != 'p' && (semi = semitone(c)) < 0)
		return -1;
	if (*p == '#') {
		semi++;
		p++;
	}
	if (*p == '.') {
		dot = true;
		p++;
	}
	if (number(&p, &o) && (o < OCT_MIN || o > OCT_MAX))
		return -1;
	if (*p == '.') {
		dot = true;
		p++;
	}
	p = skip(p);
	if (*p == ',')
		p = skip(p + 1);
	else if (*p)
		return -1;
	r->p = p;
	ms = 240000.0f / r->b / d * (dot ? 1.5f : 1);
	n->ms = (uint16_t)ms;
	n->hz = c == 'p' ? 0 : (uint16_t)lroundf(A4_HZ * exp2f((float)((int)o * 12 + semi - A4_INDEX) / 12));
	return 1;
}

bool rtttl_check(const char *s)
{
	struct rtttl r;
	struct rtttl_note n;
	int res, notes = 0;

	// printable name: the text is shown and JSON escaped
	for (const char *c = s; *c && *c != ':'; c++)
		if (*c < 0x20 || *c > 0x7e || *c == '"' || *c == '\\')
			return false;
	if (!rtttl_begin(&r, s))
		return false;
	while ((res = rtttl_next(&r, &n)) > 0)
		notes++;
	return !res && notes;
}
