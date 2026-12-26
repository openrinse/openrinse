#include "cycles.h"

#include <string.h>

#define FILL_DELAY_S		5
#define PRIME_DOSE		10
#define PURGE_DOSE		200
#define CUSTOM_DRY_C		65
#define CUSTOM_EMPTY_0_S	20
#define CUSTOM_EMPTY_4_S	15
#define CUSTOM_EMPTY_5_S	8

#define N(a)			(sizeof(a) / sizeof((a)[0]))

// Durations: STM32 built-in recipes, T + 1 s per phase, FILL T + 5 s
static const struct cycle_def cycles[CYC_COUNT] = {
	[CYC_DAILY]	  = { "Daily",		"daily",	LINK_RCP_DAILY,		3704, 70, true, true, false, 1 },
	[CYC_EXPRESS]	  = { "Express",	"express",	LINK_RCP_EXPRESS,	1320, 70, true, true, false, 1 },
	[CYC_GLASS]	  = { "Glass",		"glass",	LINK_RCP_GLASS,		 993, 70, true, true, false, 1 },
	[CYC_ECO]	  = { "Eco",		"eco",		LINK_RCP_ECO,		11374, 70, true, true, false, 1 },
	[CYC_INTENSIVE]	  = { "Intensive",	"intensive",	LINK_RCP_INTENSIVE,	6044, 70, true, true, false, 1 },
	[CYC_FRUIT]	  = { "Fruit",		"fruit",	LINK_RCP_FRUIT,		 891, 0, false, false, false, 0 },
	[CYC_MAINTENANCE] = { "Maintenance",	"maintenance",	LINK_RCP_MAINTENANCE,	3674, 72, true, false, true, 30 },
	[CYC_FLUSH]	  = { "Flush",		"flush",	LINK_RCP_FLUSH,		 212, 0, false, false, false, 0 },
	[CYC_CUSTOM]	  = { "Custom",		"custom",	LINK_RCP_UPLOADED,	   0, 0, true, true, false, 1 },
	[CYC_UV_20]	  = { "UV-C 20",	"uv_20",	LINK_RCP_UV_20,		1204, 0, false, false, false, 0 },
	[CYC_UV_60]	  = { "UV-C 60",	"uv_60",	LINK_RCP_UV_60,		3604, 0, false, false, false, 0 },
};

// Stock 4.0.6 custom time presets with the drain times of stock 10.2.2, rinse aid consistently moved to last bath; baths with fill
// and time 0 are not run
static const struct custom_time {
	uint8_t minutes;
	uint8_t fill[4];
	uint16_t bath[4];
	uint16_t detergent[4];
	uint16_t rinse[4];
	uint8_t empty[3];	// after baths 1..3
	uint16_t dry;
	uint8_t wait;
	uint16_t door;
} times[] = {
	{  15, { 0, 0, 20, 29 }, { 0, 0, 450, 286 }, { 0, 0, 34, 0 }, { 0, 0, 0, 8 }, { 0, 0, 15 }, 100, 15, 60 },
	{  20, { 0, 30, 20, 29 }, { 0, 607, 100, 250 }, { 0, 34, 0, 0 }, { 0, 0, 0, 8 }, { 0, 20, 15 }, 60, 15, 60 },
	{  25, { 0, 30, 20, 29 }, { 0, 857, 100, 300 }, { 0, 34, 0, 0 }, { 0, 0, 0, 8 }, { 0, 20, 15 }, 60, 15, 60 },
	{  30, { 0, 30, 20, 29 }, { 0, 1157, 100, 300 }, { 0, 34, 0, 0 }, { 0, 0, 0, 8 }, { 0, 20, 15 }, 60, 15, 60 },
	{  40, { 0, 30, 13, 29 }, { 0, 1600, 100, 408 }, { 0, 34, 0, 0 }, { 0, 0, 0, 8 }, { 0, 20, 15 }, 60, 15, 60 },
	{  50, { 29, 25, 13, 32 }, { 1169, 953, 100, 487 }, { 34, 0, 0, 0 }, { 0, 0, 0, 8 }, { 17, 17, 15 }, 100, 120, 0 },
	{  60, { 29, 25, 13, 32 }, { 1500, 1100, 100, 610 }, { 34, 0, 0, 0 }, { 0, 0, 0, 8 }, { 17, 17, 15 }, 100, 120, 0 },
	{  70, { 29, 25, 13, 32 }, { 1800, 1300, 100, 710 }, { 34, 0, 0, 0 }, { 0, 0, 0, 8 }, { 17, 17, 15 }, 100, 120, 0 },
	{  80, { 29, 25, 13, 32 }, { 2000, 1600, 100, 810 }, { 34, 0, 0, 0 }, { 0, 0, 0, 8 }, { 17, 17, 15 }, 100, 120, 0 },
	{ 100, { 29, 25, 13, 32 }, { 2600, 2100, 100, 910 }, { 34, 0, 0, 0 }, { 0, 0, 0, 8 }, { 17, 17, 15 }, 100, 120, 0 },
	{ 120, { 29, 25, 13, 32 }, { 3600, 2210, 100, 1000 }, { 34, 0, 0, 0 }, { 0, 0, 0, 8 }, { 17, 17, 15 }, 100, 120, 0 },
};

// Stock 4.0.6 custom temperature presets: setpoints of baths 1..4 [°C]
static const struct custom_temp {
	uint8_t temp_c;
	uint8_t bath[4];
} temps[] = {
	{ 30, { 30, 30, 30, 30 } },
	{ 40, { 40, 40, 40, 40 } },
	{ 50, { 50, 50, 50, 50 } },
	{ 60, { 60, 50, 60, 60 } },
	{ 70, { 68, 50, 70, 65 } },
};

const struct cycle_def *cycle_get(uint8_t id)
{
	return id < CYC_COUNT ? &cycles[id] : NULL;
}

int cycle_find(const char *key)
{
	for (int i = 0; i < CYC_COUNT; i++)
		if (!strcmp(cycles[i].key, key))
			return i;
	return -1;
}

const char *cycle_recipe_key(uint8_t recipe)
{
	if (recipe == LINK_RCP_DRAIN)
		return "drain";
	if (recipe == LINK_RCP_TANK)
		return "tank";
	for (int i = 0; i < CYC_COUNT; i++)
		if (cycles[i].recipe == recipe)
			return cycles[i].key;
	return "?";
}

const char *cycle_recipe_name(uint8_t recipe)
{
	if (recipe == LINK_RCP_DRAIN)
		return "Drain";
	if (recipe == LINK_RCP_TANK)
		return "Tank fill";
	for (int i = 0; i < CYC_COUNT; i++)
		if (cycles[i].recipe == recipe)
			return cycles[i].name;
	return "?";
}

static const struct custom_time *find_time(uint8_t minutes)
{
	for (size_t i = 0; i < N(times); i++)
		if (times[i].minutes == minutes)
			return &times[i];
	return NULL;
}

static const struct custom_temp *find_temp(uint8_t temp_c)
{
	for (size_t i = 0; i < N(temps); i++)
		if (temps[i].temp_c == temp_c)
			return &temps[i];
	return NULL;
}

bool custom_valid(uint8_t minutes, uint8_t temp_c)
{
	return find_time(minutes) && find_temp(temp_c);
}

uint8_t custom_next_minutes(uint8_t minutes)
{
	const struct custom_time *t = find_time(minutes);

	return t && t + 1 < times + N(times) ? t[1].minutes : times[0].minutes;
}

uint8_t custom_next_temp(uint8_t temp_c)
{
	const struct custom_temp *t = find_temp(temp_c);

	return t && t + 1 < temps + N(temps) ? t[1].temp_c : temps[0].temp_c;
}

static struct link_phase phase(uint8_t type, uint16_t time_s, uint8_t sp, uint16_t det, uint16_t rinse)
{
	return (struct link_phase){ .type = type, .setpoint_c = sp, .time_s = time_s, .detergent = det,
				    .rinse = rinse };
}

// Same structure as the STM32 built-in recipes: prime at EMPTY_0, purge at EMPTY_4 and EMPTY_5
uint8_t custom_build(uint8_t minutes, uint8_t temp_c, struct link_phase *ph)
{
	const struct custom_time *t = find_time(minutes);
	const struct custom_temp *k = find_temp(temp_c);
	uint8_t n = 0;

	if (!t || !k)
		return 0;
	ph[n++] = phase(LINK_PH_DRAIN | LINK_PHF_PRIME, CUSTOM_EMPTY_0_S, 0, PRIME_DOSE, PRIME_DOSE);
	for (int b = 0; b < 4; b++) {
		if (!t->fill[b] && !t->bath[b])
			continue;
		ph[n++] = phase(LINK_PH_FILL, t->fill[b], 0, 0, 0);
		// stock BATH_3 always pulses the wash pump
		ph[n++] = phase(b == 2 ? LINK_PH_BATH_PULSED : LINK_PH_BATH, t->bath[b], k->bath[b], t->detergent[b],
				t->rinse[b]);
		if (b < 3)
			ph[n++] = phase(LINK_PH_EMPTY, t->empty[b], 0, 0, 0);
	}
	ph[n++] = phase(LINK_PH_DRY, t->dry, CUSTOM_DRY_C, 0, 0);
	ph[n++] = phase(LINK_PH_EMPTY | LINK_PHF_PURGE, CUSTOM_EMPTY_4_S, 0, PURGE_DOSE, 0);
	ph[n++] = phase(LINK_PH_WAIT, t->wait, 0, 0, 0);
	ph[n++] = phase(LINK_PH_DRAIN | LINK_PHF_PURGE, CUSTOM_EMPTY_5_S, 0, 0, PURGE_DOSE);
	ph[n++] = phase(LINK_PH_DOOR_DRY, t->door, 0, 0, 0);
	return n;
}

uint16_t cycle_duration_s(const struct cycle_sel *s)
{
	struct link_phase ph[CUSTOM_PHASES_MAX];
	uint8_t n;
	uint32_t total = 0;

	if (s->id != CYC_CUSTOM)
		return s->id < CYC_COUNT ? cycles[s->id].duration_s : 0;
	n = custom_build(s->minutes, s->temp_c, ph);
	for (uint8_t i = 0; i < n; i++)
		total += ph[i].time_s + ((ph[i].type & LINK_PH_TYPE_MASK) == LINK_PH_FILL ? FILL_DELAY_S : 1);
	return (uint16_t)total;
}

uint8_t cycle_max_temp(const struct cycle_sel *s)
{
	struct link_phase ph[CUSTOM_PHASES_MAX];
	uint8_t n, max = 0;

	if (s->id != CYC_CUSTOM)
		return s->id < CYC_COUNT ? cycles[s->id].max_temp_c : 0;
	n = custom_build(s->minutes, s->temp_c, ph);
	for (uint8_t i = 0; i < n; i++)
		if (ph[i].setpoint_c > max)
			max = ph[i].setpoint_c;
	return max;
}
