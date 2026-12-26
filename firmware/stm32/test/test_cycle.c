#include <stdio.h>
#include <string.h>

#include "../src/core/cycle.h"
#include "cycles.h"
#include "recipe.h"
#include "stock_recipes.h"
#include "test.h"

#define DAILY_PHASES		17

// Expected Daily phase durations [s]: T + 1, FILL T + 5
static const uint32_t daily_s[DAILY_PHASES] = {
	21, 34, 1661, 18, 30, 601, 18, 18, 101, 16, 37, 301, 101, 16, 121, 9, 601,
};

static const uint8_t daily_type[DAILY_PHASES] = {
	LINK_PH_DRAIN, LINK_PH_FILL, LINK_PH_BATH, LINK_PH_EMPTY, LINK_PH_FILL, LINK_PH_BATH, LINK_PH_EMPTY,
	LINK_PH_FILL, LINK_PH_BATH_PULSED, LINK_PH_EMPTY, LINK_PH_FILL, LINK_PH_BATH, LINK_PH_DRY, LINK_PH_EMPTY,
	LINK_PH_WAIT, LINK_PH_DRAIN, LINK_PH_DOOR_DRY,
};

#define W	OUT(WASH_PUMP)
#define H	OUT(HEATER)
#define D	OUT(DRAIN_PUMP)
#define F	OUT(FILL_PUMP)

static const uint16_t daily_outputs_nv[DAILY_PHASES] = {
	D, F, W | H | OUT(DOSE_DETERGENT), D | W, F, W | H, D | W, F, W | H, D | W, F, W | H | OUT(DOSE_RINSE),
	W | H, D | W, 0, D, OUT(DOOR_RELEASE),
};

struct trace {
	uint8_t type;
	uint8_t setpoint_c;
	double max_temp_c;
	uint16_t edges[LINK_OUT_COUNT];
	uint32_t start;
	uint32_t end;
	uint16_t outputs;
	uint32_t first_on[LINK_OUT_COUNT];
	uint32_t last_on[LINK_OUT_COUNT];
	uint32_t on_ms[LINK_OUT_COUNT];
};

static struct trace tr[24];
static int tr_n;

// Runs until idle, recording per phase: duration, union of applied outputs, on-times.
static bool run_traced(uint32_t max_ms)
{
	int cur = -1;
	uint32_t t0 = sim.now;

	memset(tr, 0, sizeof(tr));
	tr_n = 0;
	while (sim.now - t0 < max_ms) {
		struct link_status st;
		uint32_t on_before[LINK_OUT_COUNT];
		uint16_t req_before = sim.requested;

		memcpy(on_before, sim.on_ms, sizeof(on_before));
		run_ms(step_ms);
		st = status_now();
		if (st.state == LINK_ST_IDLE) {
			if (cur >= 0)
				tr[cur].end = sim.now;
			return true;
		}
		if (st.phase == LINK_PHASE_NONE)
			continue;
		if (st.phase != cur) {
			if (cur >= 0)
				tr[cur].end = sim.now;
			cur = st.phase;
			tr_n = cur + 1;
			tr[cur].type = st.phase_type;
			tr[cur].setpoint_c = st.setpoint_c;
			tr[cur].start = sim.now;
		}
		tr[cur].outputs |= sim.requested;
		if (sim.temp_c > tr[cur].max_temp_c)
			tr[cur].max_temp_c = sim.temp_c;
		for (int o = 0; o < LINK_OUT_COUNT; o++) {
			tr[cur].on_ms[o] += sim.on_ms[o] - on_before[o];
			if ((sim.requested & ~req_before) & (1u << o))
				tr[cur].edges[o]++;
			if (sim.requested & (1u << o)) {
				if (!tr[cur].first_on[o])
					tr[cur].first_on[o] = sim.now - tr[cur].start + 1;
				tr[cur].last_on[o] = sim.now - tr[cur].start;
			}
		}
	}
	return false;
}

TEST(daily_nv)
{
	uint16_t a;

	power_on();
	run_ms(100);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_traced(2 * 3600 * 1000));
	CHECK_EQ(tr_n, DAILY_PHASES);
	for (int i = 0; i < tr_n; i++) {
		CHECK_EQ(tr[i].type, daily_type[i]);
		CHECK_NEAR(tr[i].end - tr[i].start, daily_s[i] * 1000, 1000);
		CHECK_EQ(tr[i].outputs, daily_outputs_nv[i]);
		if (tr[i].type == LINK_PH_FILL) {
			CHECK_NEAR(tr[i].first_on[LINK_OUT_FILL_PUMP], 5000, 20);
			CHECK_NEAR(tr[i].on_ms[LINK_OUT_FILL_PUMP], (daily_s[i] - 5) * 1000, 30);
		}
		if (tr[i].type == LINK_PH_EMPTY)
			CHECK_NEAR(tr[i].last_on[LINK_OUT_WASH_PUMP], 5000, 20);
		if (tr[i].type == LINK_PH_DOOR_DRY)
			CHECK_NEAR(tr[i].on_ms[LINK_OUT_DOOR_RELEASE], 1000, 20);
	}
	CHECK_NEAR(tr[2].on_ms[LINK_OUT_DOSE_DETERGENT], 3400, 20);
	CHECK_NEAR(tr[11].on_ms[LINK_OUT_DOSE_RINSE], 800, 20);
	for (int i = 0; i < tr_n; i++)
		if (tr[i].outputs & H)
			CHECK_NEAR(tr[i].first_on[LINK_OUT_HEATER], 2000, 30);
	CHECK(log_last(LINK_EV_CYCLE_END, &a, NULL));
	CHECK_EQ(a, LINK_END_DONE);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
}

TEST(daily_no_dose)
{
	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, LINK_START_NO_DOSE), LINK_RES_OK);
	step_ms = 50;
	CHECK(run_traced(2 * 3600 * 1000));
	step_ms = 10;
	CHECK_EQ(sim.on_ms[LINK_OUT_DOSE_DETERGENT] + sim.on_ms[LINK_OUT_DOSE_RINSE], 0);
}

TEST(daily_yv)
{
	power_on_tank(10.0, 15.0);
	run_ms(1000);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_YV, 0), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(state_now(), LINK_ST_PREFILL);
	CHECK_EQ(sim.requested, OUT(INLET_VALVE));
	CHECK(run_until_phase(0, 0, 60000));
	CHECK_NEAR(sim.on_ms[LINK_OUT_INLET_VALVE], 50500, 200);
	CHECK(run_traced(2 * 3600 * 1000));
	CHECK_EQ(tr_n, DAILY_PHASES);
	CHECK_EQ(tr[12].outputs & OUT(INLET_VALVE), OUT(INLET_VALVE));
	CHECK_NEAR(tr[12].on_ms[LINK_OUT_INLET_VALVE], 100000, 50);
	for (int i = 0; i < tr_n; i++)
		if (i != 12)
			CHECK_EQ(tr[i].outputs & OUT(INLET_VALVE), 0);
}

TEST(prefill_yv_timeout)
{
	uint16_t a;

	power_on_tank(1.0, 4.0);
	sim.valve_lps = 0;
	run_ms(1000);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_YV, 0), LINK_RES_OK);
	run_ms(99000);
	CHECK_EQ(state_now(), LINK_ST_PREFILL);
	CHECK_EQ(sim.requested, OUT(INLET_VALVE));
	run_ms(2000);
	CHECK(is_idle());
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
	CHECK(log_last(LINK_EV_CYCLE_END, &a, NULL));
	CHECK_EQ(a, LINK_END_START_FAILED);
}

// Outputs stay off for CYCLE_START_DELAY_MS after START, flagged in STATUS
TEST(start_delay)
{
	uint32_t drain0;

	power_on();
	run_ms(1000);
	CHECK_EQ(start_recipe_now(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(CYCLE_START_DELAY_MS - 100);
	CHECK_EQ(state_now(), LINK_ST_PREFILL);
	CHECK(status_now().flags & LINK_FL_START_DELAY);
	CHECK_EQ(sim.requested, 0);
	run_ms(200);
	CHECK_EQ(state_now(), LINK_ST_RUNNING);
	CHECK(!(status_now().flags & LINK_FL_START_DELAY));
	CHECK_EQ(sim.requested, OUT(DRAIN_PUMP));
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	CHECK(run_until(is_idle, 30000));

	power_on_tank(10.0, 15.0);
	run_ms(1000);
	CHECK_EQ(start_recipe_now(LINK_RCP_DAILY, LINK_FILL_YV, 0), LINK_RES_OK);
	run_ms(CYCLE_START_DELAY_MS - 100);
	CHECK_EQ(sim.requested, 0);
	run_ms(200);
	CHECK_EQ(state_now(), LINK_ST_PREFILL);
	CHECK(!(status_now().flags & LINK_FL_START_DELAY));
	CHECK_EQ(sim.requested, OUT(INLET_VALVE));
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	CHECK(run_until(is_idle, 30000));

	sim.tank_l = 18.0;
	drain0 = sim.on_ms[LINK_OUT_DRAIN_PUMP];
	CHECK_EQ(start_recipe_now(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(1000);
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	run_ms(100);
	CHECK(is_idle());
	CHECK_EQ(sim.on_ms[LINK_OUT_DRAIN_PUMP], drain0);
}

TEST(nv_water_alert)
{
	power_on_tank(2.0, 4.0);
	run_ms(1000);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(state_now(), LINK_ST_PAUSED);
	CHECK_EQ(status_now().pause_reason, LINK_PAUSE_WATER);
	CHECK_EQ(sim.requested, 0);

	CHECK_EQ(link_cmd(LINK_RESUME, NULL, 0), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(state_now(), LINK_ST_PAUSED);
	CHECK_EQ(status_now().pause_reason, LINK_PAUSE_WATER);

	sim.tank_l = 18.0;
	CHECK(run_until_phase(0, 0, 2000 + CYCLE_START_DELAY_MS));
	CHECK_EQ(log_count(LINK_EV_RESUME), 2);
}

// Nothing has run before the first phase: cancel ends at once without the cancel drain
TEST(cancel_before_first_phase)
{
	uint16_t a;

	power_on_tank(2.0, 4.0);
	run_ms(1000);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(status_now().pause_reason, LINK_PAUSE_WATER);
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	CHECK(is_idle());
	run_ms(1000);
	CHECK_EQ(sim.on_ms[LINK_OUT_DRAIN_PUMP], 0);
	CHECK(log_last(LINK_EV_CYCLE_END, &a, NULL));
	CHECK_EQ(a, LINK_END_CANCELLED);
}

// LINK_FL_DOSED: set by the first dosing pump request, kept after the end, cleared by START
TEST(dosed_flag)
{
	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(1, 1000, 60000));
	CHECK_EQ(status_now().flags & LINK_FL_DOSED, 0);
	CHECK(run_until_phase(2, 5000, 60000));
	CHECK(status_now().flags & LINK_FL_DOSED);
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	CHECK(run_until(is_idle, 20000));
	CHECK(status_now().flags & LINK_FL_DOSED);

	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, LINK_START_NO_DOSE), LINK_RES_OK);
	CHECK_EQ(status_now().flags & LINK_FL_DOSED, 0);
	CHECK(run_until_phase(3, 0, 2000000));
	CHECK_EQ(status_now().flags & LINK_FL_DOSED, 0);
}

static uint8_t start_scaled(uint8_t id, uint8_t flags, uint16_t det_pct, uint16_t rinse_pct)
{
	struct link_start s = { .recipe = id, .fill = LINK_FILL_NV, .flags = flags,
				.dose_pct = { det_pct, rinse_pct } };
	uint8_t p[LINK_PAYLOAD_MAX];

	return start_delayed(link_cmd(LINK_START, p, link_enc_start(&s, p)));
}

// Bath doses scaled per pump; prime doses unscaled; range checked
TEST(dose_scale)
{
	uint32_t det0, rinse0;

	power_on();
	step_ms = 50;
	CHECK_EQ(start_scaled(LINK_RCP_DAILY, 0, 200, 50), LINK_RES_OK);
	CHECK(run_until(is_idle, 2 * 3600 * 1000));
	CHECK_NEAR(sim.on_ms[LINK_OUT_DOSE_DETERGENT], 6800, 60);
	CHECK_NEAR(sim.on_ms[LINK_OUT_DOSE_RINSE], 400, 60);

	power_on();
	det0 = sim.on_ms[LINK_OUT_DOSE_DETERGENT];
	rinse0 = sim.on_ms[LINK_OUT_DOSE_RINSE];
	CHECK_EQ(start_scaled(LINK_RCP_DAILY, LINK_START_PRIME, 0, 0), LINK_RES_OK);
	CHECK(run_until(is_idle, 2 * 3600 * 1000));
	CHECK_NEAR(sim.on_ms[LINK_OUT_DOSE_DETERGENT] - det0, 1000, 60);
	CHECK_NEAR(sim.on_ms[LINK_OUT_DOSE_RINSE] - rinse0, 1000, 60);

	power_on();
	det0 = sim.on_ms[LINK_OUT_DOSE_DETERGENT];
	CHECK_EQ(start_scaled(LINK_RCP_MAINTENANCE, 0, 200, 100), LINK_RES_OK);
	CHECK(run_until(is_idle, 2 * 3600 * 1000));
	CHECK_NEAR(sim.on_ms[LINK_OUT_DOSE_DETERGENT] - det0, 280000, 60);

	CHECK_EQ(start_scaled(LINK_RCP_DAILY, 0, 201, 100), LINK_RES_BAD_PARAM);
	CHECK_EQ(start_scaled(LINK_RCP_DAILY, 0, 100, 201), LINK_RES_BAD_PARAM);
	step_ms = 10;
}

static bool is_paused(void)
{
	return state_now() == LINK_ST_PAUSED;
}

// Manual rinse aid: pause before each bath with a rinse-aid dose, rinse-aid pump off, detergent unchanged
TEST(rinse_manual)
{
	uint32_t det0, rinse0;

	power_on();
	step_ms = 50;
	det0 = sim.on_ms[LINK_OUT_DOSE_DETERGENT];
	rinse0 = sim.on_ms[LINK_OUT_DOSE_RINSE];
	CHECK_EQ(start_scaled(LINK_RCP_MAINTENANCE, LINK_START_RINSE_MANUAL, 100, 100), LINK_RES_OK);
	CHECK(run_until(is_paused, 120000));
	CHECK_EQ(status_now().phase, 2);
	CHECK_EQ(status_now().phase_type, LINK_PH_BATH);
	CHECK_EQ(status_now().pause_reason, LINK_PAUSE_RINSE_MANUAL);
	run_ms(600000);
	CHECK(is_paused());
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(link_cmd(LINK_RESUME, NULL, 0), LINK_RES_OK);
	CHECK(run_until(is_idle, 2 * 3600 * 1000));
	CHECK_EQ(sim.on_ms[LINK_OUT_DOSE_RINSE] - rinse0, 0);
	CHECK_NEAR(sim.on_ms[LINK_OUT_DOSE_DETERGENT] - det0, 140000, 60);
	step_ms = 10;
}

// The float marks a full tank and drops during the first fill; NV fills do not check it
TEST(nv_fill_float_drop)
{
	power_on();
	sim.float_l = 17.0;
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(1, 6000, 60000));
	CHECK_EQ(sim.requested, OUT(FILL_PUMP));
	CHECK(run_until_phase(2, 0, 40000));
	CHECK(sim.tank_l < sim.float_l);
	CHECK_NEAR(sim.on_ms[LINK_OUT_FILL_PUMP], 29000, 30);
	CHECK(run_until_phase(4, 6000, 2000000));
	CHECK_EQ(sim.requested, OUT(FILL_PUMP));
	CHECK(run_until_phase(5, 0, 40000));
	CHECK_EQ(log_count(LINK_EV_PAUSE), 0);
	CHECK_NEAR(sim.on_ms[LINK_OUT_FILL_PUMP], 54000, 60);
}

// Flush empties the machine: no tank check, pumps may run dry, valve stays closed
TEST(flush_empty_tank)
{
	static const struct link_phase fill_drain[] = {
		{ LINK_PH_DRAIN, 0, 10, 0, 0 },
		{ LINK_PH_FILL, 0, 10, 0, 0 },
		{ LINK_PH_DRAIN, 0, 10, 0, 0 },
	};
	static const struct link_phase fill_bath[] = {
		{ LINK_PH_FILL, 0, 10, 0, 0 },
		{ LINK_PH_BATH, 0, 10, 0, 0 },
		{ LINK_PH_EMPTY, 0, 10, 0, 0 },
	};
	static const uint8_t fill[] = { LINK_FILL_NV, LINK_FILL_YV };
	uint16_t a;

	for (size_t k = 0; k < sizeof(fill); k++) {
		power_on();
		sim.tank_l = 0;
		run_ms(1000);
		CHECK_EQ(start_recipe(LINK_RCP_FLUSH, fill[k], 0), LINK_RES_OK);
		run_ms(100);
		CHECK_EQ(state_now(), LINK_ST_RUNNING);
		CHECK(run_until(is_idle, 300000));
		CHECK(log_last(LINK_EV_CYCLE_END, &a, NULL));
		CHECK_EQ(a, LINK_END_DONE);
		CHECK_EQ(log_count(LINK_EV_PAUSE), 0);
		CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
		CHECK_NEAR(sim.on_ms[LINK_OUT_FILL_PUMP], 3 * 36 * 1000, 100);
		CHECK_EQ(sim.on_ms[LINK_OUT_INLET_VALVE] + sim.on_ms[LINK_OUT_HEATER] + sim.on_ms[LINK_OUT_WASH_PUMP], 0);
	}

	power_on();
	sim.tank_l = 0;
	run_ms(1000);
	CHECK_EQ(upload_and_start(fill_drain, 3, LINK_FILL_NV), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(state_now(), LINK_ST_RUNNING);
	CHECK(run_until(is_idle, 60000));

	CHECK_EQ(upload_and_start(fill_bath, 3, LINK_FILL_NV), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(state_now(), LINK_ST_PAUSED);
	CHECK_EQ(status_now().pause_reason, LINK_PAUSE_WATER);
}

// One phase of every type
static const struct link_phase all_types[] = {
	{ LINK_PH_DRAIN, 0, 20, 0, 0 },
	{ LINK_PH_FILL, 0, 20, 0, 0 },
	{ LINK_PH_BATH, 50, 120, 50, 0 },
	{ LINK_PH_BATH_PULSED, 0, 60, 0, 0 },
	{ LINK_PH_DRY, 60, 60, 0, 0 },
	{ LINK_PH_EMPTY, 0, 20, 0, 0 },
	{ LINK_PH_WAIT, 0, 30, 0, 0 },
	{ LINK_PH_UV, 0, 30, 0, 0 },
	{ LINK_PH_DOOR_DRY, 0, 30, 0, 0 },
};

#define ALL_TYPES_N	(sizeof(all_types) / sizeof(all_types[0]))

TEST(door_every_phase)
{
	static const uint32_t open_at_ms[ALL_TYPES_N] = { 3000, 8000, 3000, 2000, 15000, 2000, 5000, 5000, 300 };

	power_on();
	sim.uv_detect_low = true;
	CHECK_EQ(upload_and_start(all_types, ALL_TYPES_N, LINK_FILL_NV), LINK_RES_OK);
	for (uint8_t i = 0; i < ALL_TYPES_N; i++) {
		struct link_status st;
		uint32_t elapsed_ms;

		step_ms = 1;
		CHECK(run_until_phase(i, 0, 300000));
		run_ms(open_at_ms[i]);
		st = status_now();
		CHECK_EQ(st.phase, i);
		CHECK(sim.requested != 0 || all_types[i].type == LINK_PH_WAIT);
		elapsed_ms = st.phase_elapsed_s;

		sim.door_open = true;
		run_ms(1);
		CHECK_EQ(sim.requested, 0);
		CHECK_EQ(sim.effective, 0);
		st = status_now();
		if (all_types[i].type == LINK_PH_DOOR_DRY) {
			CHECK_EQ(st.state, LINK_ST_RUNNING);
			sim.door_open = false;
			continue;
		}
		CHECK_EQ(st.state, LINK_ST_PAUSED);
		CHECK_EQ(st.pause_reason, LINK_PAUSE_DOOR);

		step_ms = 10;
		run_ms(5000);
		CHECK_EQ(sim.requested, 0);
		CHECK_EQ(status_now().phase_elapsed_s, elapsed_ms);
		CHECK_EQ(link_cmd(LINK_RESUME, NULL, 0), LINK_RES_DOOR_OPEN);
		sim.door_open = false;
		run_ms(50);
		CHECK_EQ(link_cmd(LINK_RESUME, NULL, 0), LINK_RES_DOOR_OPEN);
		run_ms(300);
		CHECK_EQ(state_now(), LINK_ST_PAUSED);
		CHECK_EQ(sim.requested, 0);
		CHECK_EQ(link_cmd(LINK_RESUME, NULL, 0), LINK_RES_OK);
		run_ms(10);
		st = status_now();
		CHECK_EQ(st.state, LINK_ST_RUNNING);
		CHECK_EQ(st.phase, i);
		CHECK_NEAR(st.phase_elapsed_s, elapsed_ms, 1);
		CHECK(sim.requested != 0 || all_types[i].type == LINK_PH_WAIT);
	}
	step_ms = 10;
	CHECK(run_until(is_idle, 60000));
	CHECK_EQ(sim.requested, 0);
}

TEST(door_cancel_drain)
{
	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(2, 100000, 200000));
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	run_ms(5000);
	sim.door_open = true;
	run_ms(20000);
	CHECK_EQ(state_now(), LINK_ST_CANCELLING);
	CHECK_EQ(sim.requested, 0);
	sim.door_open = false;
	run_ms(300);
	CHECK_EQ(sim.requested, OUT(DRAIN_PUMP));
	CHECK(run_until(is_idle, 12000));
}

TEST(cancel)
{
	uint16_t a;
	uint32_t drain0;

	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(2, 100000, 200000));
	CHECK(sim.requested & OUT(HEATER));
	drain0 = sim.on_ms[LINK_OUT_DRAIN_PUMP];
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	CHECK_EQ(sim.requested, OUT(DRAIN_PUMP));
	CHECK_EQ(state_now(), LINK_ST_CANCELLING);
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	run_ms(15800);
	CHECK_EQ(sim.requested, OUT(DRAIN_PUMP));
	run_ms(400);
	CHECK(is_idle());
	CHECK_EQ(sim.requested, 0);
	CHECK_NEAR(sim.on_ms[LINK_OUT_DRAIN_PUMP] - drain0, 16000, 50);
	CHECK(log_last(LINK_EV_CYCLE_END, &a, NULL));
	CHECK_EQ(a, LINK_END_CANCELLED);
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_BAD_STATE);
}

TEST(pause_resume_user)
{
	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(2, 200000, 300000));
	CHECK_EQ(link_cmd(LINK_PAUSE, NULL, 0), LINK_RES_OK);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(status_now().pause_reason, LINK_PAUSE_USER);
	CHECK_EQ(link_cmd(LINK_DOOR_RELEASE, (const uint8_t[]){ 0x58, 0x02 }, 2), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(sim.requested, OUT(DOOR_RELEASE));
	run_ms(600);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(link_cmd(LINK_RESUME, NULL, 0), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP) | OUT(HEATER));
	CHECK_EQ(link_cmd(LINK_RESUME, NULL, 0), LINK_RES_BAD_STATE);
}

TEST(link_loss)
{
	struct link_frame r;
	struct link_status st;
	uint16_t a;

	power_on();
	CHECK_EQ(start_recipe_now(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	for (int i = 0; i < 300; i++) {
		CHECK(link_request(LINK_STATUS_REQ, NULL, 0, &r));
		run_ms(100);
	}
	CHECK_EQ(log_count(LINK_EV_LINK_LOST), 0);
	run_ms(1800);
	CHECK_EQ(log_count(LINK_EV_LINK_LOST), 0);
	run_ms(400);
	CHECK_EQ(log_count(LINK_EV_LINK_LOST), 1);
	CHECK_EQ(state_now(), LINK_ST_RUNNING);

	step_ms = 50;
	CHECK(run_until(is_idle, 2 * 3600 * 1000));
	step_ms = 10;
	CHECK(log_last(LINK_EV_CYCLE_END, &a, NULL));
	CHECK_EQ(a, LINK_END_DONE);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);

	CHECK(link_request(LINK_STATUS_REQ, NULL, 0, &r));
	CHECK(link_dec_status(r.payload, r.len, &st));
	CHECK(st.flags & LINK_FL_LINK_LOST);
	CHECK_EQ(st.state, LINK_ST_IDLE);
	CHECK(link_request(LINK_STATUS_REQ, NULL, 0, &r));
	CHECK(link_dec_status(r.payload, r.len, &st));
	CHECK(!(st.flags & LINK_FL_LINK_LOST));
	CHECK(log_last(LINK_EV_LINK_UP, NULL, NULL));
}

static uint8_t try_recipe(const struct link_phase *ph, uint8_t n)
{
	return upload_and_start(ph, n, LINK_FILL_NV);
}

TEST(recipe_validation)
{
	struct link_phase ok[] = {
		{ LINK_PH_DRAIN, 0, 20, 0, 0 },
		{ LINK_PH_FILL, 0, 29, 0, 0 },
		{ LINK_PH_BATH, 65, 600, 34, 8 },
		{ LINK_PH_DRY, 65, 10, 0, 0 },
		{ LINK_PH_EMPTY, 0, 20, 0, 0 },
		{ LINK_PH_DOOR_DRY, 0, 60, 0, 0 },
	};
	struct link_phase ph[25];
	uint8_t p[LINK_PAYLOAD_MAX];
	uint16_t crc;

	power_on();
	struct {
		uint8_t idx;
		struct link_phase v;
	} bad[] = {
		{ 2, { LINK_PH_BATH, 65, 7201, 0, 0 } },
		{ 1, { LINK_PH_FILL, 0, 61, 0, 0 } },
		{ 0, { LINK_PH_DRAIN, 0, 121, 0, 0 } },
		{ 2, { LINK_PH_BATH, 76, 600, 0, 0 } },
		{ 2, { LINK_PH_BATH, 19, 600, 0, 0 } },
		{ 1, { LINK_PH_FILL, 40, 29, 0, 0 } },
		{ 1, { LINK_PH_FILL, 0, 29, 10, 0 } },
		{ 3, { LINK_PH_DRY, 65, 10, 5, 0 } },
		{ 2, { LINK_PH_BATH, 65, 600, 1501, 0 } },
		{ 2, { LINK_PH_BATH, 65, 10, 0, 101 } },
		{ 2, { LINK_PH_COUNT, 0, 10, 0, 0 } },
		{ 1, { LINK_PH_EMPTY, 0, 20, 0, 0 } },	// bath without water
		{ 4, { LINK_PH_FILL, 0, 20, 0, 0 } },	// double fill, ends with water
		{ 1, { LINK_PH_FILL, 0, 11, 0, 0 } },	// too short for the heated bath (detected there)
		{ 1, { LINK_PH_FILL, 0, 0, 0, 0 } },
		{ 4, { LINK_PH_WAIT, 0, 20, 0, 0 } },	// ends with water
		{ 5, { LINK_PH_DOOR_DRY, 0, 3601, 0, 0 } },
		{ 5, { LINK_PH_UV, 0, 3601, 0, 0 } },
		{ 5, { LINK_PH_UV, 50, 60, 0, 0 } },
		{ 5, { LINK_PH_UV, 0, 60, 5, 0 } },
		{ 3, { LINK_PH_UV, 0, 60, 0, 0 } },	// water in the tub
	};
	for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
		memcpy(ph, ok, sizeof(ok));
		ph[bad[k].idx] = bad[k].v;
		CHECK_EQ(try_recipe(ph, 6), LINK_RES_RECIPE_INVALID);
		CHECK(is_idle());
	}

	// total duration above 3.5 h
	ph[0] = ok[1];
	for (int i = 0; i < 6; i++) {
		ph[1 + 2 * i] = (struct link_phase){ LINK_PH_BATH, 0, 2000, 0, 0 };
		ph[2 + 2 * i] = (struct link_phase){ LINK_PH_BATH, 0, 100, 0, 0 };
	}
	ph[13] = ok[4];
	CHECK_EQ(try_recipe(ph, 14), LINK_RES_RECIPE_INVALID);

	// phase count
	for (int i = 0; i < 25; i++)
		ph[i] = ok[0];
	CHECK_EQ(try_recipe(ph, 24), LINK_RES_OK);
	CHECK(run_until(is_idle, 24 * 22000));
	CHECK_EQ(upload_recipe(ph, 25, &crc), LINK_RES_BAD_PARAM);

	// CRC, count and missing chunk
	CHECK_EQ(upload_recipe(ok, 6, &crc), LINK_RES_OK);
	struct link_start s = { .recipe = LINK_RCP_UPLOADED, .phases = 6, .crc = (uint16_t)(crc ^ 1) };
	CHECK_EQ(link_cmd(LINK_START, p, link_enc_start(&s, p)), LINK_RES_RECIPE_INVALID);
	s.crc = crc;
	s.phases = 5;
	CHECK_EQ(link_cmd(LINK_START, p, link_enc_start(&s, p)), LINK_RES_RECIPE_INVALID);
	s.phases = 0;
	CHECK_EQ(link_cmd(LINK_START, p, link_enc_start(&s, p)), LINK_RES_RECIPE_INVALID);
	struct link_recipe r = { .index = 0, .count = 1, .ph = { ok[0] } };
	CHECK_EQ(link_cmd(LINK_RECIPE, p, link_enc_recipe(&r, p)), LINK_RES_OK);
	s.phases = 6;
	CHECK_EQ(link_cmd(LINK_START, p, link_enc_start(&s, p)), LINK_RES_RECIPE_INVALID);

	// parameters
	s = (struct link_start){ .recipe = LINK_RCP_COUNT };
	CHECK_EQ(link_cmd(LINK_START, p, link_enc_start(&s, p)), LINK_RES_BAD_PARAM);
	s = (struct link_start){ .recipe = LINK_RCP_DAILY, .fill = 2 };
	CHECK_EQ(link_cmd(LINK_START, p, link_enc_start(&s, p)), LINK_RES_BAD_PARAM);
	s = (struct link_start){ .recipe = LINK_RCP_DAILY, .flags = 0x80 };
	CHECK_EQ(link_cmd(LINK_START, p, link_enc_start(&s, p)), LINK_RES_BAD_PARAM);

	// valid upload runs; uploads refused while running
	CHECK_EQ(try_recipe(ok, 6), LINK_RES_OK);
	CHECK_EQ(upload_recipe(ok, 6, &crc), LINK_RES_BAD_STATE);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_BAD_STATE);
	CHECK(run_until(is_idle, 900000));
	CHECK_EQ(start_recipe(LINK_RCP_DRAIN, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(state_now(), LINK_ST_RUNNING);
	CHECK_EQ(sim.requested, OUT(DRAIN_PUMP));
	CHECK(run_until(is_idle, 32000));
}

// Valve until the float reports full (YV) or water pause (NV), then idle; no other output
TEST(tank_recipe)
{
	uint16_t end;

	power_on_tank(10.0, 15.0);
	run_ms(1000);
	CHECK_EQ(start_recipe(LINK_RCP_TANK, LINK_FILL_YV, 0), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(state_now(), LINK_ST_PREFILL);
	CHECK_EQ(sim.requested, OUT(INLET_VALVE));
	CHECK(run_until(is_idle, 70000));
	CHECK(log_last(LINK_EV_CYCLE_END, &end, NULL));
	CHECK_EQ(end, LINK_END_DONE);
	CHECK(status_now().inputs & LINK_IN_TANK_FULL);
	CHECK_NEAR(sim.on_ms[LINK_OUT_INLET_VALVE], 50500, 200);
	for (int o = 0; o < LINK_OUT_COUNT; o++)
		if (o != LINK_OUT_INLET_VALVE)
			CHECK_EQ(sim.on_ms[o], 0);

	power_on_tank(10.0, 15.0);
	run_ms(1000);
	CHECK_EQ(start_recipe(LINK_RCP_TANK, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(state_now(), LINK_ST_PAUSED);
	CHECK_EQ(status_now().pause_reason, LINK_PAUSE_WATER);
	CHECK_EQ(sim.requested, 0);
	sim.tank_l = 20.0;
	CHECK(run_until(is_idle, 10000));
	for (int o = 0; o < LINK_OUT_COUNT; o++)
		CHECK_EQ(sim.on_ms[o], 0);

	// tank full: ends after the start delay
	CHECK_EQ(start_recipe_now(LINK_RCP_TANK, LINK_FILL_YV, 0), LINK_RES_OK);
	CHECK(run_until(is_idle, 10000));
	CHECK_EQ(status_now().fault, 0);
	for (int o = 0; o < LINK_OUT_COUNT; o++)
		CHECK_EQ(sim.on_ms[o], 0);
}

static bool fill_pump_on(void)
{
	return sim.requested & OUT(FILL_PUMP);
}

// Tank full: set by the float, kept when the float drops, cleared by the fill pump below the float
TEST(tank_full_latch)
{
	power_on_tank(10.0, 15.0);
	run_ms(1000);
	CHECK(!(status_now().inputs & LINK_IN_TANK_FULL));
	sim.tank_l = 16.0;
	run_ms(1000);
	CHECK(status_now().inputs & LINK_IN_TANK_FULL);
	sim.tank_l = 14.0;
	run_ms(2000);
	CHECK(status_now().inputs & LINK_IN_TANK_FULL);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(1, 0, 60000));
	CHECK(status_now().inputs & LINK_IN_TANK_FULL);
	CHECK(run_until(fill_pump_on, 10000));
	run_ms(100);
	CHECK(!(status_now().inputs & LINK_IN_TANK_FULL));
	CHECK(run_until_phase(2, 0, 60000));
	CHECK_EQ(log_count(LINK_EV_PAUSE), 0);

	// float up when the pump starts, down during the fill
	power_on_tank(18.0, 17.0);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until(fill_pump_on, 60000));
	run_ms(100);
	CHECK(status_now().inputs & LINK_IN_TANK_FULL);
	CHECK(run_until_phase(2, 1000, 60000));
	CHECK(sim.tank_l < sim.float_l);
	CHECK(!(status_now().inputs & LINK_IN_TANK_FULL));
}

static const struct {
	uint8_t recipe;
	uint8_t cycle;
	const struct exp_phase *ph;
	uint8_t n;
} stock[] = {
	{ LINK_RCP_DAILY, CYC_DAILY, exp_daily, sizeof(exp_daily) / sizeof(exp_daily[0]) },
	{ LINK_RCP_EXPRESS, CYC_EXPRESS, exp_express, sizeof(exp_express) / sizeof(exp_express[0]) },
	{ LINK_RCP_GLASS, CYC_GLASS, exp_glass, sizeof(exp_glass) / sizeof(exp_glass[0]) },
	{ LINK_RCP_ECO, CYC_ECO, exp_eco, sizeof(exp_eco) / sizeof(exp_eco[0]) },
	{ LINK_RCP_INTENSIVE, CYC_INTENSIVE, exp_intensive, sizeof(exp_intensive) / sizeof(exp_intensive[0]) },
	{ LINK_RCP_MAINTENANCE, CYC_MAINTENANCE, exp_maintenance,
	  sizeof(exp_maintenance) / sizeof(exp_maintenance[0]) },
	{ LINK_RCP_FRUIT, CYC_FRUIT, exp_fruit, sizeof(exp_fruit) / sizeof(exp_fruit[0]) },
	{ LINK_RCP_FLUSH, CYC_FLUSH, exp_flush, sizeof(exp_flush) / sizeof(exp_flush[0]) },
};

static uint32_t exp_phase_ms(const struct exp_phase *e)
{
	return e->type == LINK_PH_FILL ? (e->time_s + 5u) * 1000u : (e->time_s + 1u) * 1000u;
}

// Invariants for every run: completed, no fault, no heating without water, loads off at the end
static void check_run_invariants(void)
{
	uint16_t a;

	CHECK(log_last(LINK_EV_CYCLE_END, &a, NULL));
	CHECK_EQ(a, LINK_END_DONE);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 0);
	CHECK_EQ(sim.dry_heat_ms, 0);
	CHECK_EQ(sim.requested, 0);
	for (int i = 0; i < tr_n; i++) {
		if (tr[i].outputs & H) {
			CHECK(tr[i].setpoint_c);
			CHECK(tr[i].outputs & W);
		}
		if (tr[i].outputs & (OUT(DOSE_DETERGENT) | OUT(DOSE_RINSE)))
			CHECK(tr[i].outputs & (W | D));
		CHECK((tr[i].outputs & (D | F)) != (D | F));
		CHECK(tr[i].max_temp_c < 80.0);
		if (tr[i].setpoint_c && (tr[i].outputs & H))
			CHECK(tr[i].max_temp_c < tr[i].setpoint_c + 1.5);
	}
}

// Phase order, durations, setpoints, doses and invariants of every built-in stock cycle
TEST(stock_cycles)
{
	step_ms = 50;
	for (size_t k = 0; k < sizeof(stock) / sizeof(stock[0]); k++) {
		const struct cycle_def *def = cycle_get(stock[k].cycle);
		const struct exp_phase *e = stock[k].ph;
		uint32_t total_ms = 0, heater0, t0;
		uint8_t max_sp = 0, n;
		const struct phase *ph = recipe_builtin(stock[k].recipe, &n);

		power_on();
		CHECK(ph != NULL);
		CHECK_EQ(n, stock[k].n);
		for (uint8_t i = 0; i < stock[k].n; i++) {
			total_ms += exp_phase_ms(&e[i]);
			if (e[i].setpoint_c > max_sp)
				max_sp = e[i].setpoint_c;
		}
		CHECK_EQ(def->recipe, stock[k].recipe);
		CHECK_EQ(def->duration_s, total_ms / 1000u);
		CHECK_EQ(def->max_temp_c, max_sp);
		CHECK(total_ms / 1000u <= 12600);

		heater0 = sim.on_ms[LINK_OUT_HEATER];
		CHECK_EQ(start_recipe(stock[k].recipe, LINK_FILL_NV, 0), LINK_RES_OK);
		CHECK_NEAR(status_now().remaining_s, total_ms / 1000u, 1);
		t0 = sim.now;
		CHECK(run_traced(4 * 3600 * 1000));
		CHECK_EQ(tr_n, stock[k].n);
		for (int i = 0; i < tr_n && i < stock[k].n; i++) {
			CHECK_EQ(tr[i].type, e[i].type);
			CHECK_EQ(tr[i].setpoint_c, e[i].setpoint_c);
			CHECK_NEAR(tr[i].end - tr[i].start, exp_phase_ms(&e[i]), 1000);
			CHECK_NEAR(tr[i].on_ms[LINK_OUT_DOSE_DETERGENT], e[i].detergent * 100u, 60);
			CHECK_NEAR(tr[i].on_ms[LINK_OUT_DOSE_RINSE], e[i].rinse * 100u, 60);
			if (e[i].type == LINK_PH_FILL)
				CHECK_NEAR(tr[i].on_ms[LINK_OUT_FILL_PUMP], e[i].time_s * 1000u, 60);
		}
		CHECK_NEAR(sim.now - t0, total_ms, 2000);
		check_run_invariants();
		printf("    %-12s %5u s, heater %4u s\n", def->name, (unsigned)((sim.now - t0) / 1000u),
		       (unsigned)((sim.on_ms[LINK_OUT_HEATER] - heater0) / 1000u));
	}
	step_ms = 10;
}

// Lamp only, tank empty; the lamp is off for 2 s before the door release. Refused without the UV module.
TEST(uv_cycle)
{
	static const struct {
		uint8_t recipe;
		uint8_t cycle;
		uint32_t lamp_s;
	} uv[] = {
		{ LINK_RCP_UV_20, CYC_UV_20, 1201 },
		{ LINK_RCP_UV_60, CYC_UV_60, 3601 },
	};

	for (size_t k = 0; k < sizeof(uv) / sizeof(uv[0]); k++) {
		const struct cycle_def *def = cycle_get(uv[k].cycle);
		uint32_t t0;

		power_on_tank(0, 4.0);
		run_ms(1000);
		CHECK_EQ(start_recipe(uv[k].recipe, LINK_FILL_YV, 0), LINK_RES_NO_UV);
		CHECK(is_idle());
		sim.uv_detect_low = true;
		run_ms(10);
		CHECK_EQ(start_recipe(uv[k].recipe, LINK_FILL_YV, 0), LINK_RES_OK);
		CHECK_EQ(def->recipe, uv[k].recipe);
		CHECK_EQ(status_now().remaining_s, def->duration_s);
		t0 = sim.now;
		CHECK(run_traced(2 * 3600 * 1000));
		CHECK_NEAR(sim.now - t0, def->duration_s * 1000u, 100);
		CHECK_EQ(tr_n, 3);
		CHECK_EQ(tr[0].outputs, OUT(UV_LAMP));
		CHECK_NEAR(tr[0].on_ms[LINK_OUT_UV_LAMP], uv[k].lamp_s * 1000u, 30);
		CHECK_EQ(tr[1].outputs, 0);
		CHECK_NEAR(tr[1].end - tr[1].start, 2000, 20);
		CHECK_EQ(tr[2].outputs, OUT(DOOR_RELEASE));
		CHECK_NEAR(tr[2].on_ms[LINK_OUT_DOOR_RELEASE], 1000, 20);
		CHECK_EQ(log_count(LINK_EV_PAUSE), 0);
		check_run_invariants();
	}
}

// Nothing to drain: cancel in the UV phase ends at once
TEST(uv_cancel)
{
	uint16_t a;

	power_on_tank(0, 4.0);
	sim.uv_detect_low = true;
	run_ms(1000);
	CHECK_EQ(start_recipe(LINK_RCP_UV_20, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(60000);
	CHECK_EQ(sim.requested, OUT(UV_LAMP));
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	CHECK(is_idle());
	CHECK_EQ(sim.requested, 0);
	run_ms(1000);
	CHECK_EQ(sim.on_ms[LINK_OUT_DRAIN_PUMP], 0);
	CHECK(log_last(LINK_EV_CYCLE_END, &a, NULL));
	CHECK_EQ(a, LINK_END_CANCELLED);
}

// ECO BATH_1: one heat-up in each half, no regulation in between
TEST(eco_heat_once)
{
	power_on();
	step_ms = 50;
	CHECK_EQ(start_recipe(LINK_RCP_ECO, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_traced(4 * 3600 * 1000));
	step_ms = 10;
	for (int i = 2; i <= 3; i++) {
		CHECK_EQ(tr[i].edges[LINK_OUT_HEATER], 1);
		CHECK(tr[i].last_on[LINK_OUT_HEATER] < tr[i].end - tr[i].start - 600000);
		CHECK(tr[i].max_temp_c > 49.5 && tr[i].max_temp_c < 51.0);
	}
	CHECK(tr[12].edges[LINK_OUT_HEATER] >= 1);
}

TEST(prime_purge)
{
	uint16_t b;

	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, LINK_START_NO_DOSE | LINK_START_PRIME),
		 LINK_RES_BAD_PARAM);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, LINK_START_NO_DOSE | LINK_START_PURGE),
		 LINK_RES_BAD_PARAM);

	// prime: both pumps 1 s at EMPTY_0 with the drain pump, no wash pump
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, LINK_START_PRIME), LINK_RES_OK);
	CHECK(log_last(LINK_EV_CYCLE_START, NULL, &b));
	CHECK_EQ(b, LINK_START_PRIME << 8 | LINK_FILL_NV);
	step_ms = 50;
	CHECK(run_traced(2 * 3600 * 1000));
	CHECK_EQ(tr[0].outputs, D | OUT(DOSE_DETERGENT) | OUT(DOSE_RINSE));
	CHECK_NEAR(tr[0].on_ms[LINK_OUT_DOSE_DETERGENT], 1000, 60);
	CHECK_NEAR(tr[0].on_ms[LINK_OUT_DOSE_RINSE], 1000, 60);
	CHECK_NEAR(tr[0].end - tr[0].start, 21000, 1000);
	CHECK_EQ(tr[13].on_ms[LINK_OUT_DOSE_DETERGENT], 0);
	CHECK_EQ(tr[15].on_ms[LINK_OUT_DOSE_RINSE], 0);
	check_run_invariants();

	// purge: detergent 20 s at EMPTY_4, rinse aid 20 s at EMPTY_5; both phases extended to 21 s
	sim.tank_l = 18.0;
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, LINK_START_PURGE), LINK_RES_OK);
	CHECK(run_traced(2 * 3600 * 1000));
	step_ms = 10;
	CHECK_EQ(tr[0].on_ms[LINK_OUT_DOSE_DETERGENT] + tr[0].on_ms[LINK_OUT_DOSE_RINSE], 0);
	CHECK_EQ(tr[13].type, LINK_PH_EMPTY);
	CHECK_NEAR(tr[13].on_ms[LINK_OUT_DOSE_DETERGENT], 20000, 60);
	CHECK_NEAR(tr[13].on_ms[LINK_OUT_DRAIN_PUMP], 21000, 1000);
	CHECK_NEAR(tr[13].end - tr[13].start, 21000, 100);
	CHECK_EQ(tr[15].type, LINK_PH_DRAIN);
	CHECK_NEAR(tr[15].on_ms[LINK_OUT_DOSE_RINSE], 20000, 60);
	CHECK_NEAR(tr[15].end - tr[15].start, 21000, 100);
	check_run_invariants();
}

TEST(phase_flag_validation)
{
	static const struct link_phase base[] = {
		{ LINK_PH_DRAIN | LINK_PHF_PRIME, 0, 20, 10, 10 },
		{ LINK_PH_FILL, 0, 29, 0, 0 },
		{ LINK_PH_BATH_PULSED, 65, 450, 34, 8 },
		{ LINK_PH_BATH | LINK_PHF_HEAT_ONCE, 50, 600, 0, 0 },
		{ LINK_PH_EMPTY | LINK_PHF_PURGE, 0, 15, 200, 0 },
		{ LINK_PH_DOOR_DRY, 0, 60, 0, 0 },
	};
	struct {
		uint8_t idx;
		struct link_phase v;
	} bad[] = {
		{ 0, { LINK_PH_DRAIN | LINK_PHF_PRIME | LINK_PHF_PURGE, 0, 20, 10, 10 } },
		{ 0, { LINK_PH_DRAIN | LINK_PHF_PRIME, 0, 20, 301, 0 } },
		{ 0, { LINK_PH_DRAIN | LINK_PHF_PRIME, 0, 20, 0, 0 } },
		{ 0, { LINK_PH_DRAIN, 0, 20, 10, 0 } },
		{ 1, { LINK_PH_FILL | LINK_PHF_HEAT_ONCE, 0, 29, 0, 0 } },
		{ 2, { LINK_PH_BATH_PULSED | 0x20, 65, 450, 34, 8 } },
		{ 2, { LINK_PH_BATH | LINK_PHF_PRIME, 65, 450, 34, 8 } },
		{ 3, { LINK_PH_BATH | LINK_PHF_HEAT_ONCE, 0, 600, 0, 0 } },
		{ 3, { LINK_PH_DRY | LINK_PHF_HEAT_ONCE, 65, 60, 0, 0 } },
		{ 5, { LINK_PH_DOOR_DRY | LINK_PHF_PURGE, 0, 60, 10, 0 } },
	};
	struct link_phase ph[6];
	uint32_t det0, rinse0;

	power_on();
	for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
		memcpy(ph, base, sizeof(base));
		ph[bad[k].idx] = bad[k].v;
		CHECK_EQ(try_recipe(ph, 6), LINK_RES_RECIPE_INVALID);
		CHECK(is_idle());
	}

	// uploaded flags act as on built-in recipes; prime and purge doses only with the START flags
	det0 = sim.on_ms[LINK_OUT_DOSE_DETERGENT];
	rinse0 = sim.on_ms[LINK_OUT_DOSE_RINSE];
	CHECK_EQ(try_recipe(base, 6), LINK_RES_OK);
	CHECK(run_until(is_idle, 3600 * 1000));
	CHECK_NEAR(sim.on_ms[LINK_OUT_DOSE_DETERGENT] - det0, 3400, 30);
	CHECK_NEAR(sim.on_ms[LINK_OUT_DOSE_RINSE] - rinse0, 800, 30);
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 0);
}

static uint8_t start_uploaded(const struct link_phase *ph, uint8_t n, uint8_t flags)
{
	struct link_start s = { .recipe = LINK_RCP_UPLOADED, .fill = LINK_FILL_NV, .flags = flags, .phases = n,
				.dose_pct = { 100, 100 } };
	uint8_t p[LINK_PAYLOAD_MAX];
	uint8_t res = upload_recipe(ph, n, &s.crc);

	return res != LINK_RES_OK ? res : start_delayed(link_cmd(LINK_START, p, link_enc_start(&s, p)));
}

// Every custom preset built by the ESP passes the STM32 limits; the ESP duration matches the STM32
TEST(custom_presets)
{
	struct link_phase ph[CUSTOM_PHASES_MAX];
	uint8_t minutes = custom_next_minutes(0), temp;
	uint32_t heater0;
	int count = 0;

	power_on();
	do {
		temp = custom_next_temp(0);
		do {
			struct cycle_sel sel = { CYC_CUSTOM, minutes, temp };
			uint8_t n = custom_build(minutes, temp, ph);

			CHECK(n > 0 && n <= CUSTOM_PHASES_MAX);
			CHECK_EQ(start_uploaded(ph, n, 0), LINK_RES_OK);
			CHECK_EQ(status_now().remaining_s, cycle_duration_s(&sel));
			CHECK_NEAR(cycle_duration_s(&sel), minutes * 60, minutes * 60 / 5 + 120);
			CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
			CHECK(run_until(is_idle, 20000));
			count++;
			temp = custom_next_temp(temp);
		} while (temp != custom_next_temp(0));
		minutes = custom_next_minutes(minutes);
	} while (minutes != custom_next_minutes(0));
	CHECK_EQ(count, 55);
	CHECK(!custom_build(45, 50, ph));
	CHECK(!custom_build(60, 55, ph));

	// longest and hottest preset with prime and purge
	struct cycle_sel sel = { CYC_CUSTOM, 120, 70 };
	uint8_t n = custom_build(120, 70, ph);

	heater0 = sim.on_ms[LINK_OUT_HEATER];
	CHECK_EQ(cycle_max_temp(&sel), 70);
	CHECK_EQ(start_uploaded(ph, n, LINK_START_PRIME | LINK_START_PURGE), LINK_RES_OK);
	step_ms = 50;
	CHECK(run_traced(4 * 3600 * 1000));
	step_ms = 10;
	CHECK_EQ(tr_n, n);
	check_run_invariants();
	printf("    %-12s %5u s, heater %4u s\n", "Custom 120", cycle_duration_s(&sel),
	       (unsigned)((sim.on_ms[LINK_OUT_HEATER] - heater0) / 1000u));
}

static void run_wash(const struct cycle_sel *sel, uint8_t flags, bool uv_module)
{
	struct link_phase ph[CUSTOM_PHASES_MAX];

	power_on();
	sim.uv_detect_low = uv_module;
	run_ms(100);
	if (sel->id == CYC_CUSTOM)
		CHECK_EQ(start_uploaded(ph, custom_build(sel->minutes, sel->temp_c, ph), flags), LINK_RES_OK);
	else
		CHECK_EQ(start_recipe(cycle_get(sel->id)->recipe, LINK_FILL_NV, flags), LINK_RES_OK);
	step_ms = 50;
	CHECK(run_traced(4 * 3600 * 1000));
	step_ms = 10;
	check_run_invariants();
}

// LINK_START_UV: lamp on once, in the last 60 min before the door release or the whole of a shorter wash, off 2 s
// before the release. Times and other outputs as without it. No lamp without the flag or the UV module.
TEST(uv_wash)
{
	static const struct cycle_sel sel[] = {
		{ CYC_DAILY, 0, 0 }, { CYC_EXPRESS, 0, 0 }, { CYC_GLASS, 0, 0 }, { CYC_ECO, 0, 0 },
		{ CYC_INTENSIVE, 0, 0 }, { CYC_CUSTOM, 15, 30 }, { CYC_CUSTOM, 120, 70 },
	};

	for (size_t k = 0; k < sizeof(sel) / sizeof(sel[0]); k++) {
		uint32_t on_ms[LINK_OUT_COUNT], end, door, lamp;
		const struct trace *t;
		int edges = 0;

		run_wash(&sel[k], 0, true);
		CHECK_EQ(sim.on_ms[LINK_OUT_UV_LAMP], 0);
		end = sim.now;
		memcpy(on_ms, sim.on_ms, sizeof(on_ms));

		run_wash(&sel[k], LINK_START_UV, false);
		CHECK_EQ(sim.on_ms[LINK_OUT_UV_LAMP], 0);
		CHECK_EQ(sim.now, end);

		run_wash(&sel[k], LINK_START_UV, true);
		CHECK_EQ(sim.now, end);
		for (int o = 0; o < LINK_OUT_COUNT; o++)
			if (o != LINK_OUT_UV_LAMP)
				CHECK_EQ(sim.on_ms[o], on_ms[o]);
		t = &tr[tr_n > 1 ? tr_n - 1 : 1];
		CHECK_EQ(t->type, LINK_PH_DOOR_DRY);
		CHECK_EQ(t->on_ms[LINK_OUT_UV_LAMP], 0);
		door = t->start - tr[0].start;
		lamp = (door < 3600000 ? door : 3600000) - 2000;
		CHECK_NEAR(sim.on_ms[LINK_OUT_UV_LAMP], lamp, 100);
		for (int i = 0; i < tr_n; i++)
			edges += tr[i].edges[LINK_OUT_UV_LAMP];
		CHECK_EQ(edges, 1);
		t--;
		CHECK_NEAR(t->end - t->start - t->last_on[LINK_OUT_UV_LAMP], 2000, 100);
		printf("    %-12s lamp %4u s of %5u s\n", cycle_get(sel[k].id)->name,
		       (unsigned)(sim.on_ms[LINK_OUT_UV_LAMP] / 1000u), (unsigned)(door / 1000u));
	}
}

// Recipes without a door release: no lamp. A dry UV cycle is not extended by the flag.
TEST(uv_wash_other_recipes)
{
	static const uint8_t none[] = { LINK_RCP_DRAIN, LINK_RCP_FLUSH, LINK_RCP_TANK };

	for (size_t k = 0; k < sizeof(none); k++) {
		power_on();
		sim.uv_detect_low = true;
		run_ms(100);
		CHECK_EQ(start_recipe(none[k], LINK_FILL_NV, LINK_START_UV), LINK_RES_OK);
		CHECK(run_until(is_idle, 600000));
		CHECK_EQ(sim.on_ms[LINK_OUT_UV_LAMP], 0);
	}
	CHECK_EQ(start_recipe(LINK_RCP_UV_20, LINK_FILL_NV, LINK_START_UV), LINK_RES_OK);
	CHECK(run_until(is_idle, 1300000));
	CHECK_NEAR(sim.on_ms[LINK_OUT_UV_LAMP], 1201000, 30);
}

// Pause, door and cancel switch the lamp off with the other loads
TEST(uv_wash_stop)
{
	power_on();
	sim.uv_detect_low = true;
	run_ms(100);
	CHECK_EQ(start_recipe(LINK_RCP_GLASS, LINK_FILL_NV, LINK_START_UV), LINK_RES_OK);
	CHECK(run_until_phase(5, 10000, 700000));
	CHECK_EQ(sim.requested & (OUT(UV_LAMP) | OUT(WASH_PUMP)), OUT(UV_LAMP) | OUT(WASH_PUMP));

	CHECK_EQ(link_cmd(LINK_PAUSE, NULL, 0), LINK_RES_OK);
	run_ms(10);
	CHECK_EQ(sim.requested, 0);
	run_ms(60000);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(link_cmd(LINK_RESUME, NULL, 0), LINK_RES_OK);
	run_ms(10);
	CHECK(sim.requested & OUT(UV_LAMP));

	sim.door_open = true;
	run_ms(1);
	CHECK_EQ(sim.requested, 0);
	run_ms(1000);
	sim.door_open = false;
	run_ms(1000);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(link_cmd(LINK_RESUME, NULL, 0), LINK_RES_OK);
	run_ms(10);
	CHECK(sim.requested & OUT(UV_LAMP));

	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	run_ms(10);
	CHECK_EQ(sim.requested, OUT(DRAIN_PUMP));
	CHECK(run_until(is_idle, 20000));
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
}
