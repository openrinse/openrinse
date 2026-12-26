#include "safety.h"

#include <string.h>

#include "core_priv.h"
#include "evlog.h"
#include "hw.h"
#include "recipe.h"

#define HEAT_PRIME_MS		2000u			// wash pump on-time in the phase before heating
#define TEMP_MAX_DC		800			// 80 °C
#define TEMP_ABOVE_SP_DC	100			// setpoint + 10 K
#define TEMP_REARM_DC		50			// over-temperature fault re-armed 5 K below limit
#define RISE_WINDOW_MS		300000u			// 5 min continuous heating ...
#define RISE_MIN_DC		20			// ... must raise the water by 2 K
#define PHASE_MARGIN_MS		10000u
#define CYCLE_MAX_MS		(LINK_CYCLE_MAX_S * 1000u)
#define VALVE_MAX_MS		(VALVE_FILL_MS + 5000u)	// a fill that ends on time raises no fault
#define SUP_DOOR_RELEASE_MS	1500u			// actuator coil; requests are <= 1 s
#define SUP_DOOR_RELEASE_WEIGHT	4u			// duty cycle <= 1/5
#define SUP_SERVICE_MS		5000u
#define SUP_SERVICE_WEIGHT	6u			// per output, duty cycle <= 1/7: 5 s on needs 30 s off

#define OUT(o)			BIT(LINK_OUT_##o)
#define DOSE_MASK		(OUT(DOSE_DETERGENT) | OUT(DOSE_RINSE))

static struct {
	uint16_t applied;
	uint16_t refused;
	uint32_t last;

	uint32_t wash_phase_ms;
	uint32_t fill_ms;
	bool water;
	uint32_t rise_ms;
	int16_t rise_ref;
	bool heater_lock;
	bool heated_in_phase;
	bool overtemp;

	uint8_t phase_seq;
	uint32_t phase_ms;
	bool phase_fault;
	uint32_t cycle_ms;
	bool cycle_fault;

	uint32_t valve_ms;
	bool valve_lock;
	uint32_t door_release_ms;
	uint32_t door_release_duty;
	bool door_release_lock;
	uint32_t service_duty[LINK_OUT_COUNT];
	uint16_t service_cut;
} s;

static void heater_fault(uint8_t code, uint16_t a, uint16_t b)
{
	s.heater_lock = true;
	fault_raise(code, a, b);
}

static void time_limits(const struct cycle_req *rq, uint32_t dt)
{
	if (rq->active) {
		s.cycle_ms += dt;
		if (s.cycle_ms > CYCLE_MAX_MS && !s.cycle_fault) {
			s.cycle_fault = true;
			fault_raise(LINK_FAULT_CYCLE_TIME, (uint16_t)(s.cycle_ms / 1000u), 0);
		}
	}

	if (rq->phase_seq != s.phase_seq) {
		s.phase_seq = rq->phase_seq;
		s.phase_ms = 0;
		s.phase_fault = false;
		s.heated_in_phase = false;
		s.wash_phase_ms = 0;
		s.valve_ms = 0;
		s.valve_lock = false;
		if (s.fill_ms >= WATER_FILL_MIN_MS)
			s.water = true;
		s.fill_ms = 0;
	}
	if (!rq->phase_timing)
		return;
	s.phase_ms += dt;
	if (s.phase_ms > rq->phase_nominal_ms + PHASE_MARGIN_MS && !s.phase_fault) {
		s.phase_fault = true;
		fault_raise(LINK_FAULT_PHASE_TIME, rq->phase, (uint16_t)(rq->phase_nominal_ms / 1000u));
		cycle_end_phase();
	}
}

static uint16_t combinations(uint16_t m, uint8_t ctx)
{
	uint16_t refused = 0;

	if ((m & OUT(DRAIN_PUMP)) && (m & OUT(FILL_PUMP)))
		refused |= OUT(FILL_PUMP);
	// The UV lamp needs a permission or an output test, and never runs while the door is released
	if ((m & OUT(UV_LAMP)) && ((m & OUT(DOOR_RELEASE)) || !(ctx & (CTX_UV | CTX_SERVICE))))
		refused |= OUT(UV_LAMP);
	if (!(ctx & CTX_SERVICE)) {
		if ((m & DOSE_MASK) && !(m & OUT(WASH_PUMP)) &&
		    !((ctx & CTX_DRAIN_DOSE) && (m & OUT(DRAIN_PUMP))))
			refused |= m & DOSE_MASK;
		if ((m & OUT(INLET_VALVE)) && !(ctx & CTX_VALVE))
			refused |= OUT(INLET_VALVE);
	}
	if (refused & ~s.refused)
		fault_raise(LINK_FAULT_OUTPUTS, refused, m);
	s.refused = refused;
	return (uint16_t)(m & ~refused);
}

// Duty budget: on-time counts weight times, off-time pays it back. Chained requests cannot keep an output on.
static void duty(uint32_t *budget, bool on, uint32_t dt, uint32_t weight)
{
	if (on)
		*budget += dt * weight;
	else
		*budget -= *budget < dt ? *budget : dt;
}

// Valve time counts over pauses and service runs; it restarts with a full tank, a new phase or a cycle start
static uint16_t valve_limit(uint16_t m, uint32_t dt)
{
	if (sense.tank_full) {
		s.valve_ms = 0;
		s.valve_lock = false;
		return (uint16_t)(m & ~OUT(INLET_VALVE));
	}
	if (s.applied & OUT(INLET_VALVE))
		s.valve_ms += dt;
	if (s.valve_ms > VALVE_MAX_MS && !s.valve_lock) {
		s.valve_lock = true;
		fault_raise(LINK_FAULT_VALVE_TIME, (uint16_t)(s.valve_ms / 1000u), 0);
	}
	return s.valve_lock ? (uint16_t)(m & ~OUT(INLET_VALVE)) : m;
}

// A phase that overran its time: lamp off, even if the cycle engine stays in the phase
static uint16_t uv_limit(uint16_t m, const struct cycle_req *rq)
{
	return rq->phase_timing && s.phase_fault ? (uint16_t)(m & ~OUT(UV_LAMP)) : m;
}

static uint16_t door_release_limit(uint16_t m, uint32_t dt)
{
	duty(&s.door_release_duty, s.applied & OUT(DOOR_RELEASE), dt, SUP_DOOR_RELEASE_WEIGHT);
	if (!(m & OUT(DOOR_RELEASE))) {
		s.door_release_ms = 0;
		s.door_release_lock = false;
		return m;
	}
	if (s.applied & OUT(DOOR_RELEASE))
		s.door_release_ms += dt;
	if (s.door_release_ms > SUP_DOOR_RELEASE_MS && !s.door_release_lock) {
		s.door_release_lock = true;
		fault_raise(LINK_FAULT_DOOR_RELEASE, (uint16_t)s.door_release_ms, 0);
	}
	if (s.door_release_duty > SUP_DOOR_RELEASE_MS * SUP_DOOR_RELEASE_WEIGHT)
		s.door_release_lock = true;
	return s.door_release_lock ? (uint16_t)(m & ~OUT(DOOR_RELEASE)) : m;
}

static uint16_t service_limit(uint16_t m, uint8_t ctx, uint32_t dt)
{
	bool service = ctx & CTX_SERVICE;

	for (unsigned o = 0; o < LINK_OUT_COUNT; o++) {
		duty(&s.service_duty[o], service && (s.applied & BIT(o)), dt, SUP_SERVICE_WEIGHT);
		if (s.service_duty[o] > SUP_SERVICE_MS * SUP_SERVICE_WEIGHT)
			s.service_cut |= BIT(o);
	}
	if (!service) {
		s.service_cut = 0;
		return m;
	}
	return (uint16_t)(m & ~s.service_cut);
}

static void temperature_limits(const struct cycle_req *rq)
{
	int16_t limit = TEMP_MAX_DC;

	if (sense.ntc != NTC_OK)
		return;
	if (s.heated_in_phase && rq->setpoint_c && rq->setpoint_c * 10 + TEMP_ABOVE_SP_DC < limit)
		limit = (int16_t)(rq->setpoint_c * 10 + TEMP_ABOVE_SP_DC);
	if (sense.temp_dc > limit && !s.overtemp) {
		s.overtemp = true;
		heater_fault(LINK_FAULT_OVERTEMP, (uint16_t)sense.temp_dc, (uint16_t)limit);
	} else if (sense.temp_dc < limit - TEMP_REARM_DC) {
		s.overtemp = false;
	}
}

// Wash pump may be off once primed (pulsed baths). The heater element tolerates standing water; the no-effect
// limit covers a heater without water.
static bool heater_permitted(uint16_t m, uint8_t ctx)
{
	return (m & OUT(HEATER)) && (ctx & (CTX_CYCLE | CTX_HEAT | CTX_SERVICE)) == (CTX_CYCLE | CTX_HEAT) &&
	       s.water && s.wash_phase_ms >= HEAT_PRIME_MS && !sense.door_open && sense.ntc == NTC_OK &&
	       !s.heater_lock && !s.overtemp;
}

static uint16_t heater_limit(uint16_t m, const struct cycle_req *rq, uint32_t dt)
{
	bool was_on = s.applied & OUT(HEATER);

	temperature_limits(rq);
	if (!heater_permitted(m, rq->ctx)) {
		if (was_on)
			evlog_add(LINK_EV_HEATER, 0, (uint16_t)sense.temp_dc);
		return (uint16_t)(m & ~OUT(HEATER));
	}

	if (!was_on) {
		s.rise_ms = 0;
		s.rise_ref = sense.temp_dc;
		s.heated_in_phase = true;
		evlog_add(LINK_EV_HEATER, 1, (uint16_t)sense.temp_dc);
		return m;
	}

	s.rise_ms += dt;
	if (s.rise_ms >= RISE_WINDOW_MS) {
		int16_t rise = (int16_t)(sense.temp_dc - s.rise_ref);

		if (rise < RISE_MIN_DC)
			heater_fault(LINK_FAULT_HEAT_NO_EFFECT, (uint16_t)rise, (uint16_t)sense.temp_dc);
		s.rise_ms = 0;
		s.rise_ref = sense.temp_dc;
	}

	if (s.heater_lock) {
		evlog_add(LINK_EV_HEATER, 0, (uint16_t)sense.temp_dc);
		return (uint16_t)(m & ~OUT(HEATER));
	}
	return m;
}

static void mark_dose_switching(uint16_t m)
{
	uint16_t changed = (uint16_t)((m ^ s.applied) & DOSE_MASK);

	if (changed & OUT(DOSE_DETERGENT))
		hw_dose_switching(HW_OUT_DOSE_DETERGENT, m & OUT(DOSE_DETERGENT));
	if (changed & OUT(DOSE_RINSE))
		hw_dose_switching(HW_OUT_DOSE_RINSE, m & OUT(DOSE_RINSE));
}

void safety_init(void)
{
	memset(&s, 0, sizeof(s));
	s.last = sense.now;
	hw_outputs_apply(0);
}

void safety_cycle_start(void)
{
	s.heater_lock = false;
	s.cycle_ms = 0;
	s.cycle_fault = false;
	s.water = false;
	s.fill_ms = 0;
	s.valve_ms = 0;
	s.valve_lock = false;
}

void safety_poll(const struct cycle_req *rq)
{
	uint32_t dt = sense.now - s.last;
	uint16_t m = rq->outputs;

	s.last = sense.now;
	if (s.applied & OUT(WASH_PUMP))
		s.wash_phase_ms += dt;
	if (s.applied & OUT(FILL_PUMP))
		s.fill_ms += dt;
	time_limits(rq, dt);

	if (sense.door_open)
		m = 0;
	if (!(rq->ctx & (CTX_CYCLE | CTX_SERVICE)))
		m &= OUT(DOOR_RELEASE);
	m = service_limit(m, rq->ctx, dt);
	m = combinations(m, rq->ctx);
	m = uv_limit(m, rq);
	m = valve_limit(m, dt);
	m = door_release_limit(m, dt);

	if (m & OUT(DRAIN_PUMP)) {
		s.water = false;
		s.fill_ms = 0;
	}
	m = heater_limit(m, rq, dt);

	mark_dose_switching(m);
	s.applied = m;
	hw_outputs_apply(m);
}

uint16_t safety_applied(void)
{
	return s.applied;
}

bool safety_heater_locked(void)
{
	return s.heater_lock;
}
