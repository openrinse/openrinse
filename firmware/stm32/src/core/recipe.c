#include "recipe.h"

#include <stddef.h>

#define P(type, t, sp, det, rin, fl)	{ (t), (det), (rin), LINK_PH_##type, (sp), (fl) }
#define PH(type, t, sp, det, rin)	P(type, t, sp, det, rin, 0)

// Cassette handling as stock: prime 1 s per pump at EMPTY_0, purge 20 s detergent at EMPTY_4, rinse aid at EMPTY_5
#define PRIME_DOSE		10
#define PURGE_DOSE		200

#define EMPTY_0			P(DRAIN, 20, 0, PRIME_DOSE, PRIME_DOSE, LINK_PHF_PRIME)
#define CYCLE_END(empty, wait, drain, door)				\
	P(EMPTY, empty, 0, PURGE_DOSE, 0, LINK_PHF_PURGE),		\
	PH(WAIT, wait, 0, 0, 0),					\
	P(DRAIN, drain, 0, 0, PURGE_DOSE, LINK_PHF_PURGE),		\
	PH(DOOR_DRY, door, 0, 0, 0)

// Stock 4.0.6 recipes with the drain times and DRY phases of stock 10.2.2: type, T [s], setpoint [°C], detergent,
// rinse aid [100 ms]. Rinse aid moved to last bath
static const struct phase daily[] = {
	EMPTY_0,
	PH(FILL,		  29,  0,  0, 0),	// FILL_1
	PH(BATH,		1660, 65, 34, 0),
	PH(EMPTY,		  17,  0,  0, 0),
	PH(FILL,		  25,  0,  0, 0),	// FILL_2
	PH(BATH,		 600, 40,  0, 0),
	PH(EMPTY,		  17,  0,  0, 0),
	PH(FILL,		  13,  0,  0, 0),	// FILL_3
	PH(BATH_PULSED,		 100, 20,  0, 0),
	PH(EMPTY,		  15,  0,  0, 0),
	PH(FILL,		  32,  0,  0, 0),	// FILL_4
	PH(BATH,		 300, 65,  0, 8),
	PH(DRY,			 100, 70,  0, 0),
	CYCLE_END(15, 120, 8, 600),
};

static const struct phase express[] = {
	EMPTY_0,
	PH(FILL,		  30,  0,  0, 0),	// FILL_2
	PH(BATH,		 620, 70, 34, 0),
	PH(EMPTY,		  20,  0,  0, 0),
	PH(FILL,		  20,  0,  0, 0),	// FILL_3
	PH(BATH_PULSED,		 100, 20,  0, 0),
	PH(EMPTY,		  15,  0,  0, 0),
	PH(FILL,		  29,  0,  0, 0),	// FILL_4
	PH(BATH,		 240, 65,  0, 8),
	PH(DRY,			 100, 70,  0, 0),
	CYCLE_END(17, 15, 8, 60),
};

static const struct phase glass[] = {
	EMPTY_0,
	PH(FILL,		  20,  0,  0, 0),	// FILL_3
	PH(BATH_PULSED,		 450, 65, 34, 0),
	PH(EMPTY,		  15,  0,  0, 0),
	PH(FILL,		  29,  0,  0, 0),	// FILL_4
	PH(BATH,		 240, 65,  0, 8),
	PH(DRY,			 100, 70,  0, 0),
	CYCLE_END(17, 15, 8, 60),
};

// ECO BATH_1: 6780 s at 50 °C, heat-up to the setpoint without regulation, heat-up again at 2580 s.
// Split into two heat-once phases.
static const struct phase eco[] = {
	EMPTY_0,
	PH(FILL,		  29,  0,  0, 0),	// FILL_1
	P(BATH,			2579, 50, 34, 0, LINK_PHF_HEAT_ONCE),
	P(BATH,			4200, 50,  0, 0, LINK_PHF_HEAT_ONCE),
	PH(EMPTY,		  17,  0,  0, 0),
	PH(FILL,		  25,  0,  0, 0),	// FILL_2
	PH(BATH,		 900, 30,  0, 0),
	PH(EMPTY,		  17,  0,  0, 0),
	PH(FILL,		  13,  0,  0, 0),	// FILL_3
	PH(BATH_PULSED,		 600, 30,  0, 0),
	PH(EMPTY,		  15,  0,  0, 0),
	PH(FILL,		  32,  0,  0, 0),	// FILL_4
	PH(BATH,		1700, 30,  0, 8),
	PH(DRY,			 450, 70,  0, 0),
	CYCLE_END(15, 120, 8, 600),
};

static const struct phase intensive[] = {
	EMPTY_0,
	PH(FILL,		  29,  0,  0, 0),	// FILL_1
	PH(BATH,		2200, 68, 34, 0),
	PH(EMPTY,		  17,  0,  0, 0),
	PH(FILL,		  25,  0,  0, 0),	// FILL_2
	PH(BATH,		1800, 40,  0, 0),
	PH(EMPTY,		  17,  0,  0, 0),
	PH(FILL,		  13,  0,  0, 0),	// FILL_3
	PH(BATH_PULSED,		 100, 20,  0, 0),
	PH(EMPTY,		  15,  0,  0, 0),
	PH(FILL,		  32,  0,  0, 0),	// FILL_4
	PH(BATH,		 900, 65,  0, 8),
	PH(DRY,			 100, 70,  0, 0),
	CYCLE_END(15, 120, 8, 600),
};

static const struct phase maintenance[] = {
	EMPTY_0,
	PH(FILL,		  27,  0,    0,   0),	// FILL_1
	PH(BATH,		 900, 65,    0, 500),
	PH(EMPTY,		  20,  0,    0,   0),
	PH(FILL,		  28,  0,    0,   0),	// FILL_2
	PH(BATH,		 900, 50, 1400,   0),
	PH(EMPTY,		  20,  0,    0,   0),
	PH(FILL,		  20,  0,    0,   0),	// FILL_3
	PH(BATH,		 550, 50,    0,   0),	// stock 10.2.2; 4.0.6: pulsed
	PH(EMPTY,		  20,  0,    0,   0),
	PH(FILL,		  31,  0,    0,   0),	// FILL_4
	PH(BATH,		 700, 65,    0,   0),
	PH(DRY,			 360, 72,    0,   0),
	CYCLE_END(15, 20, 10, 0),
};

// No heating, no dosing. Stock FILL_3, BATH_3, EMPTY_3 and DRY have T = 0 and are left out.
static const struct phase fruit[] = {
	PH(DRAIN,		  40,  0,  0, 0),
	PH(FILL,		  28,  0,  0, 0),	// FILL_1
	PH(BATH,		 180,  0,  0, 0),
	PH(EMPTY,		  20,  0,  0, 0),
	PH(FILL,		  29,  0,  0, 0),	// FILL_2
	PH(BATH,		 180,  0,  0, 0),
	PH(EMPTY,		  20,  0,  0, 0),
	PH(FILL,		  34,  0,  0, 0),	// FILL_4
	PH(BATH,		 180,  0,  0, 0),
	PH(EMPTY,		  15,  0,  0, 0),
	PH(WAIT,		 120,  0,  0, 0),
	PH(DRAIN,		  10,  0,  0, 0),
	PH(DOOR_DRY,		  10,  0,  0, 0),
};

// Stock 10.2.2 emptying cycle, plus the 5 s delay of a FILL phase. Empties the machine for transport: no bath phase,
// so no tank check; fill and drain pumps may run dry.
// Could probably replace this with a single simultaneous run.
static const struct phase flush[] = {
	PH(DRAIN,		  20,  0,  0, 0),
	PH(FILL,		  36,  0,  0, 0),
	PH(DRAIN,		  20,  0,  0, 0),
	PH(FILL,		  36,  0,  0, 0),
	PH(DRAIN,		  20,  0,  0, 0),
	PH(FILL,		  36,  0,  0, 0),
	PH(DRAIN,		  25,  0,  0, 0),
};

static const struct phase drain[] = {
	PH(DRAIN,		  30,  0,  0, 0),
};

// The tank is filled before the first phase (cycle.c)
static const struct phase tank[] = {
	PH(WAIT,		   1,  0,  0, 0),
};

// Dry UV-C cycles of the stock user manual: 20 or 60 min without water, then the door opens. The lamp is off for 2 s
// before the door release.
static const struct phase uv_20[] = {
	PH(UV,			1200,  0,  0, 0),
	PH(WAIT,		   1,  0,  0, 0),
	PH(DOOR_DRY,		   0,  0,  0, 0),
};

static const struct phase uv_60[] = {
	PH(UV,			3600,  0,  0, 0),
	PH(WAIT,		   1,  0,  0, 0),
	PH(DOOR_DRY,		   0,  0,  0, 0),
};

#define RECIPE(id, tab)		[id] = { tab, sizeof(tab) / sizeof(tab[0]) }

static const struct {
	const struct phase *ph;
	uint8_t n;
} builtin[LINK_RCP_COUNT] = {
	RECIPE(LINK_RCP_DAILY, daily),
	RECIPE(LINK_RCP_DRAIN, drain),
	RECIPE(LINK_RCP_EXPRESS, express),
	RECIPE(LINK_RCP_GLASS, glass),
	RECIPE(LINK_RCP_ECO, eco),
	RECIPE(LINK_RCP_INTENSIVE, intensive),
	RECIPE(LINK_RCP_MAINTENANCE, maintenance),
	RECIPE(LINK_RCP_FRUIT, fruit),
	RECIPE(LINK_RCP_FLUSH, flush),
	RECIPE(LINK_RCP_TANK, tank),
	RECIPE(LINK_RCP_UV_20, uv_20),
	RECIPE(LINK_RCP_UV_60, uv_60),
};

// Recipe limits
#define SETPOINT_MIN_C		20
#define SETPOINT_MAX_C		75
#define DOSE_MAX		1500		// 150 s per pump and phase before scaling (stock MTN: 140 s)
#define DRAIN_DOSE_MAX		300		// prime or purge, 30 s per pump (stock purge: 20 s)
#define RECIPE_TOTAL_MAX_S	12600u		// 3.5 h; stock ECO 4.0.6: 11387 s

struct type_limits {
	uint16_t time_max_s;
	bool heat;
	bool bath;		// doses, HEAT_ONCE
	bool drain;		// PRIME, PURGE
};

static const struct type_limits limits[LINK_PH_COUNT] = {
	[LINK_PH_EMPTY]		= { 120, false, false, true },
	[LINK_PH_DRAIN]		= { 120, false, false, true },
	[LINK_PH_FILL]		= { 60, false, false, false },
	[LINK_PH_BATH]		= { 7200, true, true, false },
	[LINK_PH_BATH_PULSED]	= { 7200, true, true, false },
	[LINK_PH_DRY]		= { 1800, true, false, false },
	[LINK_PH_WAIT]		= { 600, false, false, false },
	[LINK_PH_DOOR_DRY]	= { 3600, false, false, false },
	[LINK_PH_UV]		= { 3600, false, false, false },
};

#define DRAIN_DOSE_FLAGS	(LINK_PHF_PRIME | LINK_PHF_PURGE)

static struct phase upload[RECIPE_MAX_PHASES];
static uint32_t upload_mask;
static uint8_t upload_count;

const struct phase *recipe_builtin(uint8_t id, uint8_t *count)
{
	if (id >= LINK_RCP_COUNT)
		return NULL;
	*count = builtin[id].n;
	return builtin[id].ph;
}

uint32_t recipe_phase_ms(const struct phase *p, bool drain_dose)
{
	uint32_t ms = p->type == LINK_PH_FILL ? FILL_DELAY_MS + p->time_s * 1000u : (p->time_s + 1u) * 1000u;
	uint32_t dose_ms;

	if (drain_dose && (p->flags & DRAIN_DOSE_FLAGS)) {
		dose_ms = (p->detergent > p->rinse ? p->detergent : p->rinse) * 100u + DRAIN_DOSE_RUNOUT_MS;
		if (dose_ms > ms)
			ms = dose_ms;
	}
	return ms;
}

uint32_t recipe_dose_ms(const struct phase *p, bool rinse, uint16_t pct)
{
	uint32_t ms = (rinse ? p->rinse : p->detergent) * 100u;
	uint32_t avail = p->time_s * 1000u;

	if (p->flags & DRAIN_DOSE_FLAGS)
		return ms;
	ms = ms * pct / 100u;
	return ms < avail ? ms : avail;
}

// Worst case: all prime and purge doses run
static uint32_t recipe_total_s(const struct phase *ph, uint8_t n)
{
	uint32_t ms = 0;

	while (n--)
		ms += recipe_phase_ms(ph++, true);
	return ms / 1000u;
}

bool recipe_needs_water(const struct phase *ph, uint8_t n)
{
	for (; n--; ph++)
		if (ph->type == LINK_PH_BATH || ph->type == LINK_PH_BATH_PULSED || ph->type == LINK_PH_DRY)
			return true;
	return false;
}

bool recipe_needs_uv(const struct phase *ph, uint8_t n)
{
	for (; n--; ph++)
		if (ph->type == LINK_PH_UV)
			return true;
	return false;
}

static bool flags_valid(const struct phase *p, const struct type_limits *l)
{
	uint8_t f = p->flags;

	if ((f & LINK_PHF_HEAT_ONCE) && (!l->bath || !p->setpoint_c))
		return false;
	if (f & ~(LINK_PHF_HEAT_ONCE | DRAIN_DOSE_FLAGS))
		return false;
	if ((f & DRAIN_DOSE_FLAGS) == DRAIN_DOSE_FLAGS)
		return false;
	if (f & DRAIN_DOSE_FLAGS)
		return l->drain && (p->detergent || p->rinse) && p->detergent <= DRAIN_DOSE_MAX &&
		       p->rinse <= DRAIN_DOSE_MAX;
	return true;
}

// *fill_ms: fill pump time of the water in the tub, 0 without water
static bool phase_valid(const struct phase *p, uint32_t *fill_ms)
{
	const struct type_limits *l;

	if (p->type >= LINK_PH_COUNT)
		return false;
	l = &limits[p->type];
	if (p->time_s > l->time_max_s)
		return false;
	if (p->setpoint_c && (!l->heat || p->setpoint_c < SETPOINT_MIN_C || p->setpoint_c > SETPOINT_MAX_C))
		return false;
	if (!flags_valid(p, l))
		return false;
	if (!(p->flags & DRAIN_DOSE_FLAGS)) {
		if ((p->detergent || p->rinse) && !l->bath)
			return false;
		if (p->detergent > DOSE_MAX || p->rinse > DOSE_MAX)
			return false;
		if (p->detergent > p->time_s * 10u || p->rinse > p->time_s * 10u)
			return false;
	}

	switch (p->type) {
	case LINK_PH_FILL:
		if (*fill_ms || !p->time_s)
			return false;
		*fill_ms = p->time_s * 1000u;
		break;
	case LINK_PH_EMPTY:
	case LINK_PH_DRAIN:
		*fill_ms = 0;
		break;
	case LINK_PH_BATH:
	case LINK_PH_BATH_PULSED:
	case LINK_PH_DRY:
		if (!*fill_ms || (p->setpoint_c && *fill_ms < WATER_FILL_MIN_MS))
			return false;
		break;
	case LINK_PH_UV:
		if (*fill_ms)
			return false;
		break;
	default:
		break;
	}
	return true;
}

bool recipe_valid(const struct phase *ph, uint8_t n)
{
	uint32_t fill_ms = 0;

	if (n == 0 || n > RECIPE_MAX_PHASES)
		return false;
	for (uint8_t i = 0; i < n; i++)
		if (!phase_valid(&ph[i], &fill_ms))
			return false;
	return !fill_ms && recipe_total_s(ph, n) <= RECIPE_TOTAL_MAX_S;
}

uint8_t recipe_upload(const struct link_recipe *r)
{
	if (r->count == 0 || r->index + r->count > RECIPE_MAX_PHASES)
		return LINK_RES_BAD_PARAM;
	if (r->index == 0) {
		upload_mask = 0;
		upload_count = 0;
	}
	for (uint8_t i = 0; i < r->count; i++) {
		const struct link_phase *s = &r->ph[i];
		struct phase *d = &upload[r->index + i];

		d->type = s->type & LINK_PH_TYPE_MASK;
		d->flags = s->type & ~LINK_PH_TYPE_MASK;
		d->setpoint_c = s->setpoint_c;
		d->time_s = s->time_s;
		d->detergent = s->detergent;
		d->rinse = s->rinse;
		upload_mask |= 1u << (r->index + i);
	}
	if (r->index + r->count > upload_count)
		upload_count = (uint8_t)(r->index + r->count);
	return LINK_RES_OK;
}

const struct phase *recipe_uploaded(uint8_t n, uint16_t crc)
{
	uint16_t c = LINK_CRC_INIT;

	if (n == 0 || n != upload_count || upload_mask != (1u << n) - 1u)
		return NULL;
	for (uint8_t i = 0; i < n; i++) {
		struct link_phase lp = {
			.type = upload[i].type | upload[i].flags,
			.setpoint_c = upload[i].setpoint_c,
			.time_s = upload[i].time_s,
			.detergent = upload[i].detergent,
			.rinse = upload[i].rinse,
		};
		uint8_t buf[LINK_PHASE_LEN];

		link_enc_phase(&lp, buf);
		c = link_crc16(c, buf, sizeof(buf));
	}
	return c == crc ? upload : NULL;
}
