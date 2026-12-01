#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"

#include "app.h"
#include "evlog.h"
#include "pumps.h"
#include "settings.h"
#include "wallclock.h"

#define SCAN_RECORDS		1000	// about 25 cycles

#define COAST_RINSE		0x8000u
#define COAST_INCOMPLETE	0x4000u
#define COAST_EDGES		0x3fffu

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static struct pump_info pumps[PUMPS];
static uint32_t warn_seq;

static bool no_coast(const struct pump_info *p)
{
	for (int i = p->n - 1; i >= 0; i--)
		if (!p->m[i].incomplete)
			return !p->m[i].edges;
	return false;
}

static void add(uint16_t a, uint16_t b, uint32_t unix)
{
	struct pump_info *p = &pumps[a & COAST_RINSE ? 1 : 0];
	struct pump_meas m = {
		.unix = unix,
		.edges = a & COAST_EDGES,
		.last_01ms = b,
		.incomplete = a & COAST_INCOMPLETE,
	};
	bool was = p->warning;

	if (p->n == PUMP_HISTORY)
		memmove(p->m, p->m + 1, sizeof(p->m[0]) * (PUMP_HISTORY - 1));
	else
		p->n++;
	p->m[p->n - 1] = m;
	p->warning = no_coast(p);
	if (p->warning && !was)
		warn_seq++;
}

static void scan(const struct evlog_rec *r, void *arg)
{
	if (r->src == EVLOG_SRC_STM32 && r->code == LINK_EV_DOSE_COAST)
		add(r->a, r->b, r->flags & EVLOG_TIME_UNIX ? r->time : 0);
}

void pumps_init(void)
{
	evlog_each_latest(SCAN_RECORDS, scan, NULL);
}

void pumps_on_log(const struct link_log_entry *e)
{
	uint32_t unix = wallclock_valid() ? (uint32_t)time(NULL) : 0;

	if (e->code != LINK_EV_DOSE_COAST)
		return;
	taskENTER_CRITICAL(&lock);
	add(e->a, e->b, unix);
	taskEXIT_CRITICAL(&lock);
	app_changed();
}

void pumps_get(unsigned pump, struct pump_info *out)
{
	memset(out, 0, sizeof(*out));
	if (pump >= PUMPS)
		return;
	taskENTER_CRITICAL(&lock);
	*out = pumps[pump];
	taskEXIT_CRITICAL(&lock);
	out->warning = out->warning && settings_get(SET_PUMP_CHECK);
}

uint8_t pumps_warnings(void)
{
	uint8_t w = 0;

	if (!settings_get(SET_PUMP_CHECK))
		return 0;
	taskENTER_CRITICAL(&lock);
	for (int i = 0; i < PUMPS; i++)
		w |= pumps[i].warning ? 1u << i : 0;
	taskEXIT_CRITICAL(&lock);
	return w;
}

uint32_t pumps_warning_seq(void)
{
	uint32_t s;

	taskENTER_CRITICAL(&lock);
	s = warn_seq;
	taskEXIT_CRITICAL(&lock);
	return s;
}
