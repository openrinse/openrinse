#include "cycle.h"

#include <stddef.h>
#include <string.h>

#include "core_priv.h"
#include "evlog.h"
#include "recipe.h"
#include "safety.h"

#define CANCEL_DRAIN_MS		16000u		// stock cancel drain
#define THERMO_MIN_OFF_MS	180000u		// stock thermostat minimum off-time
#define DOOR_RELEASE_MAX_MS	1000u
#define SERVICE_MAX_MS		5000u
#define UV_WASH_MS		3600000u	// LINK_START_UV: at most as long as the long dry cycle
#define UV_OFF_MS		2000u		// lamp off before the door release

#define OUT(o)			BIT(LINK_OUT_##o)
#define START_FLAGS		(LINK_START_NO_DOSE | LINK_START_PRIME | LINK_START_PURGE | \
				 LINK_START_RINSE_MANUAL | LINK_START_UV)

static struct {
	uint8_t state;
	uint8_t resume_state;
	uint8_t pause_reason;
	uint8_t end_reason;
	uint8_t recipe_id;
	uint8_t fill;
	uint8_t start_flags;
	uint16_t dose_pct[2];
	const struct phase *ph;
	uint8_t nph;
	uint8_t phase;
	uint8_t phase_seq;
	uint32_t phase_ms;
	uint32_t active_ms;
	uint32_t cancel_ms;
	uint32_t prefill_ms;
	uint32_t delay_ms;
	bool needs_water;
	uint32_t last;

	uint32_t det_ms;
	uint32_t rinse_ms;
	bool det_on;
	bool rinse_on;
	bool heat;
	bool heat_armed;
	uint32_t heat_off_ms;
	bool heat_done;
	bool valve_done;
	bool ran;		// a phase other than UV was entered since START
	bool dosed;		// a dosing pump was requested since START

	uint32_t door_release_left;
	uint32_t service_left;
	uint8_t service_out;

	struct cycle_req req;
} c;

static int16_t temp_or_invalid(void)
{
	return sense.ntc == NTC_OK ? sense.temp_dc : LINK_TEMP_INVALID;
}

static void finish(uint8_t reason)
{
	evlog_add(LINK_EV_CYCLE_END, reason, (uint16_t)(c.active_ms / 1000u));
	c.state = LINK_ST_IDLE;
	c.phase = LINK_PHASE_NONE;
	c.pause_reason = LINK_PAUSE_NONE;
	c.heat = false;
	evlog_set_cycle(false, c.recipe_id, LINK_PHASE_NONE);
}

static void pause(uint8_t reason)
{
	c.resume_state = c.state;
	c.state = LINK_ST_PAUSED;
	c.pause_reason = reason;
	c.det_on = false;
	c.rinse_on = false;
	evlog_add(LINK_EV_PAUSE, reason, 0);
}

static bool rinse_manual(const struct phase *p)
{
	return (c.start_flags & LINK_START_RINSE_MANUAL) && p->rinse &&
	       (p->type == LINK_PH_BATH || p->type == LINK_PH_BATH_PULSED);
}

static void enter_phase(uint8_t i)
{
	c.state = LINK_ST_RUNNING;
	c.ran |= c.ph[i].type != LINK_PH_UV;
	c.phase = i;
	c.phase_seq++;
	c.phase_ms = 0;
	c.det_ms = 0;
	c.rinse_ms = 0;
	c.det_on = false;
	c.rinse_on = false;
	c.heat = false;
	c.heat_armed = true;
	c.heat_done = false;
	c.valve_done = false;
	evlog_set_cycle(true, c.recipe_id, i);
	evlog_add(LINK_EV_PHASE, c.ph[i].type, (uint16_t)temp_or_invalid());
	if (rinse_manual(&c.ph[i]))
		pause(LINK_PAUSE_RINSE_MANUAL);
}

static void next_phase(void)
{
	if (c.phase + 1u >= c.nph)
		finish(LINK_END_DONE);
	else
		enter_phase((uint8_t)(c.phase + 1u));
}

static void start_cancel(uint8_t reason)
{
	if (c.state == LINK_ST_CANCELLING) {
		if (reason == LINK_END_ABORTED)
			c.end_reason = reason;
		return;
	}
	if (!c.ran) {
		finish(reason);
		return;
	}
	c.state = LINK_ST_CANCELLING;
	c.end_reason = reason;
	c.cancel_ms = 0;
	c.phase = LINK_PHASE_NONE;
	c.pause_reason = LINK_PAUSE_NONE;
	c.heat = false;
	c.det_on = false;
	c.rinse_on = false;
}

static void heat_set(bool on)
{
	if (c.heat && !on) {
		c.heat_off_ms = c.phase_ms;
		c.heat_armed = false;
	}
	c.heat = on;
}

// Stock thermostat: no hysteresis, minimum off-time; heats at once on phase entry.
static uint16_t thermostat(const struct phase *p)
{
	if (!p->setpoint_c || sense.ntc != NTC_OK)
		heat_set(false);
	else if (sense.temp_dc >= p->setpoint_c * 10)
		heat_set(false);
	else if (!c.heat && (c.heat_armed || c.phase_ms - c.heat_off_ms >= THERMO_MIN_OFF_MS))
		heat_set(true);
	return c.heat ? OUT(HEATER) : 0;
}

// One heat-up to the setpoint, no re-heating
static uint16_t heat_once(const struct phase *p)
{
	if (!c.heat_done && p->setpoint_c && sense.ntc == NTC_OK && sense.temp_dc >= p->setpoint_c * 10)
		c.heat_done = true;
	c.heat = !c.heat_done && p->setpoint_c && sense.ntc == NTC_OK;
	return c.heat ? OUT(HEATER) : 0;
}

static uint16_t heating(const struct phase *p)
{
	return p->type == LINK_PH_DRY || (p->flags & LINK_PHF_HEAT_ONCE) ? heat_once(p) : thermostat(p);
}

// Prime and purge doses run in drain phases and only when requested at START
static bool drain_dose(const struct phase *p)
{
	return ((p->flags & LINK_PHF_PRIME) && (c.start_flags & LINK_START_PRIME)) ||
	       ((p->flags & LINK_PHF_PURGE) && (c.start_flags & LINK_START_PURGE));
}

static uint32_t phase_ms(uint8_t i)
{
	return recipe_phase_ms(&c.ph[i], drain_dose(&c.ph[i]));
}

static uint16_t dosing(const struct phase *p, uint32_t dt, bool run)
{
	if (c.det_on)
		c.det_ms += dt;
	if (c.rinse_on)
		c.rinse_ms += dt;
	run = run && !(c.start_flags & LINK_START_NO_DOSE);
	c.det_on = run && c.det_ms < recipe_dose_ms(p, false, c.dose_pct[0]);
	c.rinse_on = run && !(c.start_flags & LINK_START_RINSE_MANUAL) &&
		     c.rinse_ms < recipe_dose_ms(p, true, c.dose_pct[1]);
	return (c.det_on ? OUT(DOSE_DETERGENT) : 0) | (c.rinse_on ? OUT(DOSE_RINSE) : 0);
}

// UINT32_MAX: no door release in the rest of the recipe
static uint32_t door_release_in(void)
{
	uint32_t ms = 0;

	for (uint8_t i = c.phase; i < c.nph; i++) {
		if (c.ph[i].type == LINK_PH_DOOR_DRY)
			return ms > c.phase_ms ? ms - c.phase_ms : 0;
		ms += phase_ms(i);
	}
	return UINT32_MAX;
}

// LINK_START_UV: lamp on for the whole wash, or its last hour if it is longer
static bool uv_wash(void)
{
	uint32_t left;

	if (!(c.start_flags & LINK_START_UV))
		return false;
	left = door_release_in();
	return left > UV_OFF_MS && left <= UV_WASH_MS;
}

static void phase_outputs(const struct phase *p, struct cycle_req *r, uint32_t dt)
{
	uint16_t m = 0;

	switch (p->type) {
	case LINK_PH_EMPTY:
	case LINK_PH_DRAIN:
		m = OUT(DRAIN_PUMP);
		if (p->type == LINK_PH_EMPTY && c.phase_ms < EMPTY_WASH_MS)
			m |= OUT(WASH_PUMP);
		if (drain_dose(p)) {
			m |= dosing(p, dt, true);
			r->ctx |= CTX_DRAIN_DOSE;
		}
		break;
	case LINK_PH_FILL:
		// No float check: the float marks a full tank and drops during the first fill
		if (c.phase_ms >= FILL_DELAY_MS)
			m = OUT(FILL_PUMP);
		break;
	case LINK_PH_BATH:
		m = OUT(WASH_PUMP) | heating(p) | dosing(p, dt, true);
		break;
	case LINK_PH_BATH_PULSED:
		if (c.phase_ms % PULSE_PERIOD_MS < PULSE_ON_MS)
			m = OUT(WASH_PUMP);
		m |= heating(p) | dosing(p, dt, m & OUT(WASH_PUMP));
		break;
	case LINK_PH_DRY:
		m = OUT(WASH_PUMP) | heating(p);
		if (c.fill == LINK_FILL_YV && !c.valve_done) {
			if (sense.tank_full || c.phase_ms >= VALVE_FILL_MS) {
				c.valve_done = true;
			} else {
				m |= OUT(INLET_VALVE);
				r->ctx |= CTX_VALVE;
			}
		}
		break;
	case LINK_PH_DOOR_DRY:
		if (c.phase_ms < DOOR_DRY_PULSE_MS)
			m = OUT(DOOR_RELEASE);
		break;
	case LINK_PH_UV:
		m = OUT(UV_LAMP);
		r->ctx |= CTX_UV;
		break;
	default:
		break;
	}
	if (p->setpoint_c) {
		r->ctx |= CTX_HEAT;
		r->setpoint_c = p->setpoint_c;
	}
	if (uv_wash()) {
		m |= OUT(UV_LAMP);
		r->ctx |= CTX_UV;
	}
	r->outputs = m;
}

static void prefill_poll(struct cycle_req *r, uint32_t dt)
{
	if (sense.door_open) {
		pause(LINK_PAUSE_DOOR);
		return;
	}
	r->ctx = CTX_CYCLE;
	if (c.needs_water && !sense.tank_full && c.fill == LINK_FILL_NV) {
		pause(LINK_PAUSE_WATER);
	} else if (c.delay_ms < CYCLE_START_DELAY_MS) {
		c.delay_ms += dt;
	} else if (!c.needs_water || sense.tank_full) {
		enter_phase(0);
	} else if (c.prefill_ms >= VALVE_FILL_MS) {
		finish(LINK_END_START_FAILED);
	} else {
		c.prefill_ms += dt;
		r->outputs = OUT(INLET_VALVE);
		r->ctx |= CTX_VALVE;
	}
}

// A water pause comes only from PREFILL: nothing has run, so a full tank continues without a resume request
static void water_resume(void)
{
	if (c.pause_reason == LINK_PAUSE_WATER && sense.tank_full && !sense.door_open) {
		c.state = c.resume_state;
		c.pause_reason = LINK_PAUSE_NONE;
		evlog_add(LINK_EV_RESUME, 0, 0);
	}
}

static void running_poll(struct cycle_req *r, uint32_t dt)
{
	const struct phase *p = &c.ph[c.phase];

	// DOOR_DRY opens the door itself; loads are off in that phase
	if (sense.door_open && p->type != LINK_PH_DOOR_DRY) {
		pause(LINK_PAUSE_DOOR);
		return;
	}
	r->ctx = CTX_CYCLE;
	if (!INJECTED(phase_clock_stall))
		c.phase_ms += dt;
	if (c.phase_ms >= phase_ms(c.phase)) {
		next_phase();
		if (c.state != LINK_ST_RUNNING)
			return;
		p = &c.ph[c.phase];
	}
	phase_outputs(p, r, dt);
}

static void cancel_poll(struct cycle_req *r, uint32_t dt)
{
	r->ctx = CTX_CYCLE;
	if (sense.door_open)
		return;
	c.cancel_ms += dt;
	if (c.cancel_ms >= CANCEL_DRAIN_MS) {
		finish(c.end_reason);
		return;
	}
	r->outputs = OUT(DRAIN_PUMP);
}

static uint32_t countdown(uint32_t *left, uint32_t dt)
{
	if (*left > dt)
		*left -= dt;
	else
		*left = 0;
	return *left;
}

static void manual_requests(struct cycle_req *r, uint32_t dt)
{
	if (countdown(&c.door_release_left, dt))
		r->outputs |= OUT(DOOR_RELEASE);
	// The door release ends an output test: the UV lamp must be off before the door opens
	if (c.state != LINK_ST_IDLE || c.door_release_left)
		c.service_left = 0;
	if (countdown(&c.service_left, dt)) {
		r->outputs |= BIT(c.service_out);
		r->ctx |= CTX_SERVICE;
	}
}

void cycle_init(void)
{
	memset(&c, 0, sizeof(c));
	c.state = LINK_ST_IDLE;
	c.phase = LINK_PHASE_NONE;
	c.last = sense.now;
}

void cycle_poll(void)
{
	struct cycle_req *r = &c.req;
	uint32_t dt = sense.now - c.last;

	c.last = sense.now;
	memset(r, 0, sizeof(*r));

	switch (c.state) {
	case LINK_ST_PREFILL:
		prefill_poll(r, dt);
		break;
	case LINK_ST_RUNNING:
		running_poll(r, dt);
		break;
	case LINK_ST_CANCELLING:
		cancel_poll(r, dt);
		break;
	case LINK_ST_PAUSED:
		water_resume();
		break;
	default:
		break;
	}
	if (r->outputs & (OUT(DOSE_DETERGENT) | OUT(DOSE_RINSE)))
		c.dosed = true;
	r->phase_timing = c.state == LINK_ST_RUNNING;
	r->active = c.state == LINK_ST_PREFILL || c.state == LINK_ST_RUNNING || c.state == LINK_ST_CANCELLING;
	if (r->active)
		c.active_ms += dt;
	manual_requests(r, dt);

	r->phase = c.phase;
	r->phase_seq = c.phase_seq;
	r->phase_nominal_ms = c.phase != LINK_PHASE_NONE ? phase_ms(c.phase) : 0;
}

const struct cycle_req *cycle_request(void)
{
	return &c.req;
}

uint8_t cycle_start(const struct link_start *s)
{
	const struct phase *ph;
	uint8_t n;

	if (c.state != LINK_ST_IDLE)
		return LINK_RES_BAD_STATE;
	if (s->fill > LINK_FILL_YV || (s->flags & ~START_FLAGS))
		return LINK_RES_BAD_PARAM;
	if ((s->flags & LINK_START_NO_DOSE) && (s->flags & (LINK_START_PRIME | LINK_START_PURGE)))
		return LINK_RES_BAD_PARAM;
	if (s->dose_pct[0] > LINK_DOSE_PCT_MAX || s->dose_pct[1] > LINK_DOSE_PCT_MAX)
		return LINK_RES_BAD_PARAM;
	if (s->recipe == LINK_RCP_UPLOADED) {
		n = s->phases;
		ph = recipe_uploaded(n, s->crc);
		if (!ph)
			return LINK_RES_RECIPE_INVALID;
	} else {
		ph = recipe_builtin(s->recipe, &n);
		if (!ph)
			return LINK_RES_BAD_PARAM;
	}
	if (!recipe_valid(ph, n))
		return LINK_RES_RECIPE_INVALID;
	if (recipe_needs_uv(ph, n) && !sense.uv_detect_low)
		return LINK_RES_NO_UV;
	if (sense.door_open)
		return LINK_RES_DOOR_OPEN;
	if (sense.ntc != NTC_OK || sense.aux_fault)
		return LINK_RES_FAULT;

	c.ph = ph;
	c.nph = n;
	c.recipe_id = s->recipe;
	c.fill = s->fill;
	c.start_flags = s->flags;
	if (!sense.uv_detect_low)	// no UV module: the wash runs without the lamp
		c.start_flags &= (uint8_t)~LINK_START_UV;
	c.dose_pct[0] = s->dose_pct[0];
	c.dose_pct[1] = s->dose_pct[1];
	c.active_ms = 0;
	c.service_left = 0;
	c.door_release_left = 0;
	c.phase = LINK_PHASE_NONE;
	c.pause_reason = LINK_PAUSE_NONE;
	c.ran = false;
	c.dosed = false;
	c.prefill_ms = 0;
	c.delay_ms = 0;
	c.needs_water = s->recipe == LINK_RCP_TANK || recipe_needs_water(ph, n);
	fault_clear();
	safety_cycle_start();
	evlog_set_cycle(true, c.recipe_id, 0);
	evlog_add(LINK_EV_CYCLE_START, s->recipe, (uint16_t)(s->flags << 8 | s->fill));
	c.state = LINK_ST_PREFILL;
	return LINK_RES_OK;
}

uint8_t cycle_pause(void)
{
	switch (c.state) {
	case LINK_ST_PREFILL:
	case LINK_ST_RUNNING:
		pause(LINK_PAUSE_USER);
		return LINK_RES_OK;
	case LINK_ST_PAUSED:
		return LINK_RES_OK;
	default:
		return LINK_RES_BAD_STATE;
	}
}

uint8_t cycle_resume(void)
{
	if (c.state != LINK_ST_PAUSED)
		return LINK_RES_BAD_STATE;
	if (sense.door_open)
		return LINK_RES_DOOR_OPEN;
	c.state = c.resume_state;
	c.pause_reason = LINK_PAUSE_NONE;
	c.door_release_left = 0;
	evlog_add(LINK_EV_RESUME, 0, 0);
	return LINK_RES_OK;
}

uint8_t cycle_cancel(void)
{
	if (c.state == LINK_ST_IDLE)
		return LINK_RES_BAD_STATE;
	if (c.state != LINK_ST_CANCELLING)
		evlog_add(LINK_EV_CANCEL, 0, 0);
	start_cancel(LINK_END_CANCELLED);
	return LINK_RES_OK;
}

uint8_t cycle_door_release(uint16_t ms)
{
	if (c.state != LINK_ST_IDLE && c.state != LINK_ST_PAUSED)
		return LINK_RES_BAD_STATE;
	if (ms == 0 || ms > DOOR_RELEASE_MAX_MS)
		return LINK_RES_BAD_PARAM;
	c.door_release_left = ms;
	return LINK_RES_OK;
}

uint8_t cycle_service(uint8_t output, uint16_t ms)
{
	if (output == LINK_OUT_NONE) {
		c.service_left = 0;
		return LINK_RES_OK;
	}
	if (c.state != LINK_ST_IDLE)
		return LINK_RES_BAD_STATE;
	// The heater needs water in the tub and a primed wash pump; a single-output test cannot meet that.
	if (output >= LINK_OUT_COUNT || output == LINK_OUT_HEATER || ms == 0 || ms > SERVICE_MAX_MS ||
	    (output == LINK_OUT_DOOR_RELEASE && ms > DOOR_RELEASE_MAX_MS))
		return LINK_RES_BAD_PARAM;
	if (sense.door_open)
		return LINK_RES_DOOR_OPEN;
	c.service_out = output;
	c.service_left = ms;
	evlog_add(LINK_EV_SERVICE, output, ms);
	return LINK_RES_OK;
}

void cycle_end_phase(void)
{
	if (c.state == LINK_ST_RUNNING && !INJECTED(ignore_phase_end))
		next_phase();
}

void cycle_on_fault(uint8_t code)
{
	switch (code) {
	case LINK_FAULT_NTC_OPEN:
	case LINK_FAULT_NTC_SHORT:
	case LINK_FAULT_NTC_RANGE:
	case LINK_FAULT_OVERTEMP:
	case LINK_FAULT_CYCLE_TIME:
		if (c.state != LINK_ST_IDLE)
			start_cancel(LINK_END_ABORTED);
		break;
	case LINK_FAULT_VALVE_TIME:
		if (c.state == LINK_ST_PREFILL)
			finish(LINK_END_START_FAILED);
		break;
	default:
		break;
	}
}

static uint32_t remaining_after(uint8_t phase)
{
	uint32_t s = 0;

	for (uint8_t i = (uint8_t)(phase + 1u); i < c.nph; i++)
		s += phase_ms(i) / 1000u;
	return s;
}

uint8_t cycle_state(void)
{
	return c.state;
}

void cycle_status(struct link_status *st)
{
	uint32_t remaining = 0;

	st->state = c.state;
	st->pause_reason = c.pause_reason;
	st->recipe = c.recipe_id;
	st->phase = c.phase;
	st->phase_type = 0;
	st->phase_elapsed_s = 0;
	st->phase_total_s = 0;
	st->setpoint_c = 0;

	if (c.phase != LINK_PHASE_NONE) {
		const struct phase *p = &c.ph[c.phase];
		uint32_t total = phase_ms(c.phase);

		st->phase_type = p->type;
		st->phase_elapsed_s = (uint16_t)(c.phase_ms / 1000u);
		st->phase_total_s = (uint16_t)(total / 1000u);
		st->setpoint_c = p->setpoint_c;
		remaining = (total > c.phase_ms ? total - c.phase_ms : 0) / 1000u;
		remaining += remaining_after(c.phase);
	} else if (c.state == LINK_ST_CANCELLING) {
		remaining = (CANCEL_DRAIN_MS - c.cancel_ms) / 1000u;
	} else if (c.state != LINK_ST_IDLE) {
		remaining = phase_ms(0) / 1000u + remaining_after(0);
	}
	st->remaining_s = (uint16_t)remaining;
	st->flags |= c.fill == LINK_FILL_YV ? LINK_FL_FILL_YV : 0;
	st->flags |= c.start_flags & LINK_START_NO_DOSE ? LINK_FL_NO_DOSE : 0;
	st->flags |= c.dosed ? LINK_FL_DOSED : 0;
	st->flags |= c.state == LINK_ST_PREFILL && c.delay_ms < CYCLE_START_DELAY_MS ? LINK_FL_START_DELAY : 0;
}
