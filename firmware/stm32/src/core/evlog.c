#include "evlog.h"

#include <stddef.h>
#include <string.h>

#include "link_msg.h"

#define EVLOG_MAGIC		0x0b0b1062u	// changes with the store layout

struct evlog_store evlog_store __attribute__((section(".noinit")));

static bool interrupted;
static uint8_t interrupted_recipe;
static uint8_t interrupted_phase;

static uint32_t checksum(void)
{
	const uint8_t *p = (const uint8_t *)&evlog_store;
	size_t n = offsetof(struct evlog_store, sum);
	uint32_t s = EVLOG_MAGIC;

	while (n--)
		s = ((s << 5) | (s >> 27)) + *p++;
	return s;
}

static void seal(void)
{
	evlog_store.sum = checksum();
}

bool evlog_init(enum hw_reset_cause cause)
{
	struct evlog_store *st = &evlog_store;
	bool valid = st->magic == EVLOG_MAGIC && st->sum == checksum() && st->count <= EVLOG_SIZE;
	bool corrupt = !valid && cause != HW_RESET_POWER_ON;
	uint32_t stale = checksum();

	if (valid) {
		st->boot++;
	} else {
		// RAM content after power-on differs between starts: the id tells a new store from the old one
		memset(st, 0, sizeof(*st));
		st->magic = EVLOG_MAGIC;
		st->id = (uint16_t)(stale ^ stale >> 16 ^ hw_millis());
	}
	interrupted = valid && st->cycle_active;
	interrupted_recipe = st->cycle_recipe;
	interrupted_phase = st->cycle_phase;
	st->cycle_active = 0;
	seal();

	if (corrupt)
		evlog_add(LINK_EV_LOG_CORRUPT, 0, 0);
	evlog_add(LINK_EV_BOOT, (uint16_t)cause, st->boot);
	return !corrupt;
}

void evlog_add(uint8_t code, uint16_t a, uint16_t b)
{
	struct evlog_store *st = &evlog_store;
	struct evlog_entry *e = &st->e[st->head & (EVLOG_SIZE - 1)];

	e->t_ms = hw_millis();
	e->a = a;
	e->b = b;
	e->code = code;
	e->phase = st->cycle_active ? st->cycle_phase : LINK_PHASE_NONE;
	e->boot = st->boot;
	e->reserved = 0;
	st->head++;
	if (st->count < EVLOG_SIZE)
		st->count++;
	seal();
}

void evlog_set_cycle(bool active, uint8_t recipe, uint8_t phase)
{
	evlog_store.cycle_active = active;
	evlog_store.cycle_recipe = recipe;
	evlog_store.cycle_phase = phase;
	seal();
}

bool evlog_cycle_interrupted(uint8_t *recipe, uint8_t *phase)
{
	*recipe = interrupted_recipe;
	*phase = interrupted_phase;
	return interrupted;
}

uint16_t evlog_id(void)
{
	return evlog_store.id;
}

uint16_t evlog_head(void)
{
	return evlog_store.head;
}

uint8_t evlog_boot(void)
{
	return evlog_store.boot;
}

uint16_t evlog_read(uint16_t from, struct evlog_entry *out, uint8_t max, uint8_t *count)
{
	const struct evlog_store *st = &evlog_store;
	uint16_t oldest = (uint16_t)(st->head - st->count);
	uint16_t avail;
	uint8_t n = 0;

	if ((uint16_t)(from - oldest) > st->count)
		from = oldest;
	avail = (uint16_t)(st->head - from);
	while (n < max && n < avail) {
		out[n] = st->e[(uint16_t)(from + n) & (EVLOG_SIZE - 1)];
		n++;
	}
	*count = n;
	return from;
}
