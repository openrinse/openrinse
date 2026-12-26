#include <string.h>

#include "test.h"

#include "core.h"
#include "../src/core/core_priv.h"
#include "../src/core/cycle.h"
#include "../src/core/safety.h"

static bool is_cancelling(void)
{
	return state_now() == LINK_ST_CANCELLING;
}

static void start_daily_bath1(uint32_t elapsed_ms)
{
	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(2, elapsed_ms, 3600000));
}

static void expect_abort(uint8_t fault)
{
	uint16_t a;

	CHECK_EQ(status_now().fault, fault);
	CHECK_EQ(state_now(), LINK_ST_CANCELLING);
	run_ms(step_ms);
	CHECK_EQ(sim.requested, OUT(DRAIN_PUMP));
	CHECK(run_until(is_idle, 17000));
	CHECK_EQ(sim.requested, 0);
	CHECK(log_last(LINK_EV_CYCLE_END, &a, NULL));
	CHECK_EQ(a, LINK_END_ABORTED);
	CHECK_EQ(status_now().fault, fault);
}

static void ntc_fault_in_bath(int mv, uint8_t fault)
{
	start_daily_bath1(60000);
	CHECK(sim.requested & OUT(HEATER));
	sim.ntc_override_mv = mv;
	run_ms(10);
	CHECK_EQ(sim.requested & OUT(HEATER), 0);
	CHECK_EQ(status_now().temp_dc, LINK_TEMP_INVALID);
	run_ms(400);
	CHECK_EQ(state_now(), LINK_ST_RUNNING);
	CHECK(run_until(is_cancelling, 200));
	expect_abort(fault);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_FAULT);
}

TEST(ntc_open)
{
	ntc_fault_in_bath(0, LINK_FAULT_NTC_OPEN);
}

TEST(ntc_short)
{
	ntc_fault_in_bath(3300, LINK_FAULT_NTC_SHORT);
}

TEST(ntc_range)
{
	ntc_fault_in_bath(sim_mv_for_temp(97.0), LINK_FAULT_NTC_RANGE);
}

TEST(ntc_idle)
{
	power_on();
	sim.ntc_override_mv = 50;
	run_ms(2000);
	CHECK_EQ(status_now().fault, LINK_FAULT_NTC_OPEN);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_FAULT);
	sim.ntc_override_mv = -1;
	run_ms(100);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
}

TEST(ntc_conversion)
{
	static const double t[] = { -5.0, 10.0, 24.0, 40.0, 64.0, 79.0, 90.0 };

	power_on();
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		sim.ntc_override_mv = sim_mv_for_temp(t[i]);
		run_ms(10);
		CHECK_NEAR(status_now().temp_dc, (int)(t[i] * 10.0), 3);
	}
}

TEST(overtemp_absolute)
{
	uint16_t b;

	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(1, 1000, 60000));
	sim.ntc_override_mv = sim_mv_for_temp(79.5);
	run_ms(10);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
	CHECK(status_now().flags & LINK_FL_NTC_VALID);
	sim.ntc_override_mv = sim_mv_for_temp(80.5);
	run_ms(10);
	CHECK_EQ(status_now().fault, LINK_FAULT_OVERTEMP);
	CHECK(log_last(LINK_FAULT_OVERTEMP, NULL, &b));
	CHECK_EQ(b, 800);
	CHECK(status_now().flags & LINK_FL_HEATER_LOCK);
	expect_abort(LINK_FAULT_OVERTEMP);
}

TEST(overtemp_bath)
{
	uint16_t b;

	start_daily_bath1(60000);
	CHECK(sim.requested & OUT(HEATER));
	sim.ntc_override_mv = sim_mv_for_temp(74.5);
	run_ms(10);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
	sim.ntc_override_mv = sim_mv_for_temp(75.5);
	run_ms(10);
	CHECK_EQ(status_now().fault, LINK_FAULT_OVERTEMP);
	CHECK(log_last(LINK_FAULT_OVERTEMP, NULL, &b));
	CHECK_EQ(b, 750);
	expect_abort(LINK_FAULT_OVERTEMP);
}

TEST(overtemp_idle)
{
	power_on();
	sim.ntc_override_mv = sim_mv_for_temp(82.0);
	run_ms(10);
	CHECK_EQ(status_now().fault, LINK_FAULT_OVERTEMP);
	CHECK_EQ(log_count(LINK_FAULT_OVERTEMP), 1);
	run_ms(1000);
	CHECK_EQ(log_count(LINK_FAULT_OVERTEMP), 1);
}

TEST(overtemp_setpoint)
{
	static const struct link_phase rcp[] = {
		{ LINK_PH_FILL, 0, 30, 0, 0 },
		{ LINK_PH_BATH, 40, 600, 0, 0 },
		{ LINK_PH_EMPTY, 0, 20, 0, 0 },
	};
	uint16_t b;

	power_on();
	CHECK_EQ(upload_and_start(rcp, 3, LINK_FILL_NV), LINK_RES_OK);
	CHECK(run_until_phase(1, 20000, 100000));
	CHECK(sim.requested & OUT(HEATER));
	sim.ntc_override_mv = sim_mv_for_temp(49.5);
	run_ms(10);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
	sim.ntc_override_mv = sim_mv_for_temp(50.5);
	run_ms(10);
	CHECK_EQ(status_now().fault, LINK_FAULT_OVERTEMP);
	CHECK(log_last(LINK_FAULT_OVERTEMP, NULL, &b));
	CHECK_EQ(b, 500);
	expect_abort(LINK_FAULT_OVERTEMP);
}

TEST(heater_no_water)
{
	static const struct link_phase rcp[] = {
		{ LINK_PH_FILL, 0, 0, 0, 0 },
		{ LINK_PH_BATH, 65, 60, 0, 0 },
		{ LINK_PH_EMPTY, 0, 20, 0, 0 },
	};

	// refused by validation; the supervisor rule itself: supervisor_filter
	power_on();
	CHECK_EQ(upload_and_start(rcp, 3, LINK_FILL_NV), LINK_RES_RECIPE_INVALID);
	CHECK_EQ(sim.on_ms[LINK_OUT_HEATER], 0);
}

// Pulsed bath: heater on during pump pauses once the pump has run 2 s in the phase
TEST(heater_pulsed)
{
	static const struct link_phase rcp[] = {
		{ LINK_PH_FILL, 0, 13, 0, 0 },
		{ LINK_PH_BATH_PULSED, 40, 120, 0, 0 },
		{ LINK_PH_EMPTY, 0, 20, 0, 0 },
	};
	uint32_t heat_only_ms = 0;
	double t0;

	power_on();
	CHECK_EQ(upload_and_start(rcp, 3, LINK_FILL_NV), LINK_RES_OK);
	CHECK(run_until_phase(1, 0, 30000));
	run_ms(1990);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP));
	run_ms(20);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP) | OUT(HEATER));
	t0 = sim.temp_c;
	for (int i = 0; i < 6000; i++) {
		run_ms(10);
		if (sim.requested == OUT(HEATER))
			heat_only_ms += 10;
	}
	CHECK_NEAR(heat_only_ms, 20000, 100);
	CHECK(sim.temp_c > t0 + 3.0);
	CHECK(run_until(is_idle, 100000));
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
}

static bool heater_locked(void)
{
	return status_now().flags & LINK_FL_HEATER_LOCK;
}

// No temperature rise: heating stops for the rest of the cycle, the cycle completes, fault kept until next start
TEST(heat_no_effect)
{
	uint32_t t_on, heater_ms;
	uint16_t a;

	power_on();
	sim.heater_broken = true;
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(2, 0, 100000));
	for (int i = 0; i < 2000 && !(sim.requested & OUT(HEATER)); i++)
		run_ms(10);
	t_on = sim.now;
	CHECK(run_until(heater_locked, 400000));
	CHECK_NEAR(sim.now - t_on, 300000, 50);
	CHECK_EQ(status_now().fault, LINK_FAULT_HEAT_NO_EFFECT);
	CHECK_EQ(state_now(), LINK_ST_RUNNING);
	CHECK_EQ(sim.requested & OUT(HEATER), 0);
	CHECK(sim.requested & OUT(WASH_PUMP));

	heater_ms = sim.on_ms[LINK_OUT_HEATER];
	step_ms = 50;
	CHECK(run_until(is_idle, 4000000));
	step_ms = 10;
	CHECK_EQ(sim.on_ms[LINK_OUT_HEATER], heater_ms);
	CHECK_EQ(log_count(LINK_FAULT_HEAT_NO_EFFECT), 1);
	CHECK(log_last(LINK_EV_CYCLE_END, &a, NULL));
	CHECK_EQ(a, LINK_END_DONE);
	CHECK_EQ(status_now().fault, LINK_FAULT_HEAT_NO_EFFECT);
	CHECK(heater_locked());

	sim.tank_l = 18.0;
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
	CHECK(!heater_locked());
}

TEST(phase_timeout)
{
	uint16_t a, b;

	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(1000);
	CHECK_EQ(status_now().phase, 0);
	core_inject.phase_clock_stall = true;
	run_ms(29900);
	CHECK_EQ(status_now().phase, 0);
	CHECK_EQ(log_count(LINK_FAULT_PHASE_TIME), 0);
	run_ms(200);
	CHECK_EQ(status_now().phase, 1);
	CHECK(log_last(LINK_FAULT_PHASE_TIME, &a, &b));
	CHECK_EQ(a, 0);
	CHECK_EQ(b, 21);
	CHECK_EQ(status_now().fault, LINK_FAULT_PHASE_TIME);
	core_inject.phase_clock_stall = false;
	run_ms(36000);
	CHECK_EQ(status_now().phase, 2);
	CHECK_EQ(state_now(), LINK_ST_RUNNING);
}

TEST(cycle_timeout)
{
	uint16_t a;

	power_on();
	step_ms = 50;
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(1000);
	core_inject.phase_clock_stall = true;
	core_inject.ignore_phase_end = true;
	run_ms(4 * 3600000 - 2000 - CYCLE_START_DELAY_MS);
	CHECK_EQ(state_now(), LINK_ST_RUNNING);
	CHECK_EQ(log_count(LINK_FAULT_PHASE_TIME), 1);
	run_ms(1100);
	CHECK(log_last(LINK_FAULT_CYCLE_TIME, &a, NULL));
	CHECK_EQ(a, 14400);
	expect_abort(LINK_FAULT_CYCLE_TIME);
	step_ms = 10;
}

TEST(aux_input)
{
	static const uint8_t bad[] = { 0x0, 0x1, 0x2 };
	uint16_t a;

	for (size_t i = 0; i < sizeof(bad); i++) {
		power_on();
		sim.aux = bad[i];
		run_ms(250);
		CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
		run_ms(100);
		CHECK_EQ(status_now().fault, LINK_FAULT_AUX_INPUT);
		CHECK(log_last(LINK_FAULT_AUX_INPUT, &a, NULL));
		CHECK_EQ(a, bad[i]);
		CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_FAULT);
		CHECK(is_idle());
		CHECK_EQ(status_now().inputs & (LINK_IN_DET_SENSE | LINK_IN_RINSE_SENSE),
			 (bad[i] & 1 ? LINK_IN_DET_SENSE : 0) | (bad[i] & 2 ? LINK_IN_RINSE_SENSE : 0));
	}
	sim.aux = 0x3;
	run_ms(400);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
}

TEST(dose_feedback)
{
	struct link_service sv = { .output = LINK_OUT_DOSE_DETERGENT, .ms = 2000 };
	uint8_t p[8];

	power_on();
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_OK);
	run_ms(2500);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);

	sim.dose_feedback_broken = true;
	sv.output = LINK_OUT_DOSE_RINSE;
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_OK);
	run_ms(500);
	CHECK_EQ(status_now().fault, LINK_FAULT_AUX_INPUT);
	sim.dose_feedback_broken = false;
}

TEST(output_combinations)
{
	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 0);
	// service output in a cycle is refused before it reaches the supervisor
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, (const uint8_t[]){ LINK_OUT_FILL_PUMP, 0xe8, 0x03 }, 3),
		 LINK_RES_BAD_STATE);
	CHECK_EQ(sim.requested, OUT(DRAIN_PUMP));
}

TEST(service_output)
{
	uint8_t p[3];
	struct link_service sv;

	power_on();
	sim.tank_l = 0;
	run_ms(500);
	sv = (struct link_service){ LINK_OUT_FILL_PUMP, 3000 };
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_OK);
	run_ms(100);
	CHECK_EQ(sim.requested, OUT(FILL_PUMP));
	run_ms(2950);
	CHECK_EQ(sim.requested, 0);
	CHECK_NEAR(sim.on_ms[LINK_OUT_FILL_PUMP], 3000, 30);

	sv = (struct link_service){ LINK_OUT_INLET_VALVE, 5000 };
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_OK);
	run_ms(1000);
	CHECK_EQ(sim.requested, OUT(INLET_VALVE));
	sv = (struct link_service){ LINK_OUT_NONE, 0 };
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_OK);
	run_ms(10);
	CHECK_EQ(sim.requested, 0);

	sv = (struct link_service){ LINK_OUT_DOSE_RINSE, 5000 };
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_OK);
	run_ms(6000);
	CHECK_NEAR(sim.on_ms[LINK_OUT_DOSE_RINSE], 5000, 30);
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 0);

	sv = (struct link_service){ LINK_OUT_HEATER, 1000 };
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_BAD_PARAM);
	sv = (struct link_service){ LINK_OUT_WASH_PUMP, 5001 };
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_BAD_PARAM);
	sv = (struct link_service){ LINK_OUT_DOOR_RELEASE, 1001 };
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_BAD_PARAM);
	sv = (struct link_service){ LINK_OUT_COUNT, 1000 };
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_BAD_PARAM);
	sim.door_open = true;
	run_ms(10);
	sv = (struct link_service){ LINK_OUT_WASH_PUMP, 1000 };
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_DOOR_OPEN);
	sim.door_open = false;
	run_ms(300);
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_OK);
	run_ms(500);
	sim.door_open = true;
	run_ms(1);
	CHECK_EQ(sim.requested, 0);
	sim.door_open = false;
	CHECK_EQ(sim.on_ms[LINK_OUT_HEATER], 0);
}

TEST(door_release_cmd)
{
	uint8_t p[2];
	struct link_door_release d = { 600 };

	power_on();
	CHECK_EQ(link_cmd(LINK_DOOR_RELEASE, p, link_enc_door_release(&d, p)), LINK_RES_OK);
	run_ms(1000);
	CHECK_NEAR(sim.on_ms[LINK_OUT_DOOR_RELEASE], 600, 20);
	d.ms = 1001;
	CHECK_EQ(link_cmd(LINK_DOOR_RELEASE, p, link_enc_door_release(&d, p)), LINK_RES_BAD_PARAM);
	d.ms = 0;
	CHECK_EQ(link_cmd(LINK_DOOR_RELEASE, p, link_enc_door_release(&d, p)), LINK_RES_BAD_PARAM);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	d.ms = 600;
	CHECK_EQ(link_cmd(LINK_DOOR_RELEASE, p, link_enc_door_release(&d, p)), LINK_RES_BAD_STATE);
}

static void service(uint8_t output, uint16_t ms)
{
	struct link_service sv = { output, ms };
	uint8_t p[3];

	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_OK);
}

static void door_release(uint16_t ms)
{
	struct link_door_release d = { ms };
	uint8_t p[2];

	CHECK_EQ(link_cmd(LINK_DOOR_RELEASE, p, link_enc_door_release(&d, p)), LINK_RES_OK);
}

TEST(service_chain)
{
	power_on();
	run_ms(1000);
	CHECK(sense.tank_full);
	service(LINK_OUT_INLET_VALVE, 5000);
	run_ms(100);
	CHECK_EQ(sim.requested, 0);

	sim.tank_l = 0;
	run_ms(1000);
	for (int i = 0; i < 24; i++) {
		service(LINK_OUT_FILL_PUMP, 5000);
		run_ms(4900);
		service(LINK_OUT_NONE, 0);
	}
	// 5 s, then the budget paid back at 1/6 over the remaining 115 s
	CHECK(sim.on_ms[LINK_OUT_FILL_PUMP] < 5000 + 115000 / 6 + 500);
	service(LINK_OUT_FILL_PUMP, 5000);
	run_ms(5000);
	CHECK(sim.requested == 0);
	run_ms(30000);
	sim.on_ms[LINK_OUT_FILL_PUMP] = 0;
	service(LINK_OUT_FILL_PUMP, 5000);
	run_ms(5100);
	CHECK_NEAR(sim.on_ms[LINK_OUT_FILL_PUMP], 5000, 30);
}

TEST(door_release_duty)
{
	power_on();
	run_ms(500);
	for (int i = 0; i < 30; i++) {
		door_release(1000);
		run_ms(1000);
	}
	CHECK(sim.on_ms[LINK_OUT_DOOR_RELEASE] < 30000 / 5 + 1500);
	CHECK_EQ(log_count(LINK_FAULT_DOOR_RELEASE), 0);
}

TEST(ntc_intermittent)
{
	power_on();
	CHECK_EQ(start_recipe(LINK_RCP_ECO, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(2, 60000, 3600000));
	CHECK(sim.requested & OUT(HEATER));
	for (int i = 0; i < 10 && state_now() == LINK_ST_RUNNING; i++) {
		sim.ntc_override_mv = 50;
		run_ms(400);
		sim.ntc_override_mv = -1;
		run_ms(100);
	}
	CHECK_EQ(status_now().fault, LINK_FAULT_NTC_OPEN);
	CHECK_EQ(state_now(), LINK_ST_CANCELLING);

	// a short dropout now and then is not a fault
	CHECK(run_until(is_idle, 20000));
	CHECK_EQ(start_recipe(LINK_RCP_ECO, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(2, 60000, 3600000));
	for (int i = 0; i < 60; i++) {
		sim.ntc_override_mv = 50;
		run_ms(50);
		sim.ntc_override_mv = -1;
		run_ms(950);
	}
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
	CHECK_EQ(state_now(), LINK_ST_RUNNING);
}

TEST(led_colour)
{
	uint8_t p[8];
	struct link_led l = { .mode = LINK_LED_FIXED, .brightness = 255, .level = { 0, 0, 255 } };

	power_on();
	run_ms(10);
	CHECK_EQ(sim.led, 0x7);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(10);
	CHECK_EQ(sim.led, 0x3);
	CHECK_EQ(link_cmd(LINK_PAUSE, NULL, 0), LINK_RES_OK);
	run_ms(10);
	CHECK_EQ(sim.led, 0x6);
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	CHECK(run_until(is_idle, 20000));
	CHECK_EQ(link_cmd(LINK_LED, p, link_enc_led(&l, p)), LINK_RES_OK);
	run_ms(10);
	CHECK_EQ(sim.led, 0x1);
	l.mode = 2;
	CHECK_EQ(link_cmd(LINK_LED, p, link_enc_led(&l, p)), LINK_RES_BAD_PARAM);
	CHECK_EQ(link_cmd(LINK_LED, p, 5), LINK_RES_BAD_LENGTH);
	sim.ntc_override_mv = 0;
	run_ms(2000);
	CHECK_EQ(sim.led, 0x4);
	CHECK(sim.buzzer_hz == 0);
}

TEST(led_fade)
{
	uint8_t p[8];
	struct link_led l = { .mode = LINK_LED_FIXED, .brightness = 200, .fade_ms = 1000, .level = { 255, 0, 255 } };

	power_on();
	run_ms(10);
	CHECK(sim.led_level[0] == 255 && sim.led_level[1] == 255 && sim.led_level[2] == 255);
	CHECK_EQ(link_cmd(LINK_LED, p, link_enc_led(&l, p)), LINK_RES_OK);
	run_ms(500);
	CHECK(sim.led_level[0] >= 222 && sim.led_level[0] <= 233);
	CHECK(sim.led_level[1] >= 122 && sim.led_level[1] <= 133);
	CHECK_EQ(sim.led_level[2], sim.led_level[0]);
	run_ms(510);
	CHECK(sim.led_level[0] == 200 && sim.led_level[1] == 0 && sim.led_level[2] == 200);

	l.brightness = 0;
	l.fade_ms = 200;
	CHECK_EQ(link_cmd(LINK_LED, p, link_enc_led(&l, p)), LINK_RES_OK);
	run_ms(100);
	CHECK(sim.led_level[0] > 0 && sim.led_level[0] < 200);
	run_ms(110);
	CHECK_EQ(sim.led, 0);

	l = (struct link_led){ .mode = LINK_LED_AUTO, .brightness = 100, .fade_ms = 400 };
	CHECK_EQ(link_cmd(LINK_LED, p, link_enc_led(&l, p)), LINK_RES_OK);
	run_ms(410);
	CHECK(sim.led_level[0] == 100 && sim.led_level[1] == 100 && sim.led_level[2] == 100);
	CHECK_EQ(start_recipe_now(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(200);
	CHECK(sim.led_level[0] > 0 && sim.led_level[0] < 100 && sim.led_level[1] == 100);
	run_ms(210);
	CHECK(sim.led_level[0] == 0 && sim.led_level[1] == 100 && sim.led_level[2] == 100);

	sim.ntc_override_mv = 0;
	run_ms(2000);
	CHECK(status_now().fault != LINK_FAULT_NONE);
	CHECK(sim.led_level[0] == 255 && sim.led_level[1] == 0 && sim.led_level[2] == 0);
}

// Coast-down results become log entries: pump, incomplete flag, edges, last edge [0.1 ms]
TEST(dose_coast_log)
{
	uint16_t a, b;

	power_on();
	sim.coast[1] = (struct hw_coast){ .edges = 17, .last_us = 41315, .incomplete = false };
	sim.coast_ready[1] = true;
	run_ms(10);
	CHECK(log_last(LINK_EV_DOSE_COAST, &a, &b));
	CHECK_EQ(a, 0x8000 | 17);
	CHECK_EQ(b, 413);
	sim.coast[0] = (struct hw_coast){ .edges = 0, .last_us = 0, .incomplete = true };
	sim.coast_ready[0] = true;
	run_ms(10);
	CHECK(log_last(LINK_EV_DOSE_COAST, &a, &b));
	CHECK_EQ(a, 0x4000);
	CHECK_EQ(b, 0);
	CHECK_EQ(log_count(LINK_EV_DOSE_COAST), 2);
}

TEST(led_rgb)
{
	uint8_t p[8];
	struct link_led l = { .mode = LINK_LED_FIXED, .brightness = 255, .level = { 255, 128, 10 } };

	power_on();
	CHECK_EQ(link_cmd(LINK_LED, p, link_enc_led(&l, p)), LINK_RES_OK);
	run_ms(1);
	CHECK(sim.led_level[0] == 255 && sim.led_level[1] == 128 && sim.led_level[2] == 10);
	l.brightness = 128;
	l.fade_ms = 200;
	CHECK_EQ(link_cmd(LINK_LED, p, link_enc_led(&l, p)), LINK_RES_OK);
	run_ms(210);
	CHECK(sim.led_level[0] == 128 && sim.led_level[1] == 64 && sim.led_level[2] == 5);
	l.mode = LINK_LED_AUTO;
	CHECK_EQ(link_cmd(LINK_LED, p, link_enc_led(&l, p)), LINK_RES_OK);
	run_ms(210);
	CHECK(sim.led_level[0] == 128 && sim.led_level[1] == 128 && sim.led_level[2] == 128);
}

TEST(clock_event)
{
	power_on();
	run_ms(100);
	CHECK_EQ(log_count(LINK_EV_CLOCK), 0);
	sim.clock = 2;
	run_ms(10);
	CHECK_EQ(log_count(LINK_EV_CLOCK), 1);
	run_ms(10);
	CHECK_EQ(log_count(LINK_EV_CLOCK), 1);
}

TEST(core_alive)
{
	power_on();
	run_ms(500);
	CHECK(core_alive());
	for (int m = 0; m < MOD_COUNT; m++) {
		core_inject.stall_mask = (uint8_t)(1u << m);
		run_ms(90);
		CHECK(core_alive());
		run_ms(30);
		CHECK(!core_alive());
		core_inject.stall_mask = 0;
		run_ms(10);
		CHECK(core_alive());
	}
	sim_step(150);
	core_poll();
	CHECK(!core_alive());
	run_ms(10);
	CHECK(!core_alive());
}

TEST(reset_in_cycle)
{
	struct link_frame r;
	struct link_status st;
	struct link_info info;

	start_daily_bath1(100000);
	sim.now += 300;
	reboot(HW_RESET_IWDG);
	CHECK_EQ(sim.requested, 0);
	CHECK(sim.apply_calls > 0);
	run_ms(10);
	CHECK_EQ(sim.requested, 0);
	CHECK(link_request(LINK_STATUS_REQ, NULL, 0, &r));
	CHECK(link_dec_status(r.payload, r.len, &st));
	CHECK_EQ(st.state, LINK_ST_IDLE);
	CHECK_EQ(st.fault, LINK_FAULT_WATCHDOG);
	CHECK(st.flags & LINK_FL_INTERRUPTED);
	CHECK_EQ(log_count(LINK_FAULT_WATCHDOG), 1);
	CHECK_EQ(log_count(LINK_FAULT_INTERRUPTED), 1);
	CHECK(link_request(LINK_INFO_REQ, NULL, 0, &r));
	CHECK(link_dec_info(r.payload, r.len, &info));
	CHECK_EQ(info.reset_cause, HW_RESET_IWDG);
	CHECK_EQ(info.boot_count, 1);

	CHECK_EQ(start_recipe(LINK_RCP_DRAIN, LINK_FILL_NV, 0), LINK_RES_OK);
	st = status_now();
	CHECK(!(st.flags & LINK_FL_INTERRUPTED));
	CHECK_EQ(st.fault, LINK_FAULT_NONE);
	run_ms(100);
	CHECK_EQ(sim.requested, OUT(DRAIN_PUMP));

	reboot(HW_RESET_SOFTWARE);
	CHECK_EQ(status_now().fault, LINK_FAULT_INTERRUPTED);
	run_ms(100);
	reboot(HW_RESET_SOFTWARE);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
}

static void supervise(const struct cycle_req *rq, uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 10) {
		sim_step(10);
		sense.now = hw_millis();
		safety_poll(rq);
	}
}

// A new cycle clears the heater lock; the heater stays off until the over-temperature has re-armed
TEST(overtemp_restart)
{
	struct cycle_req rq = { .ctx = CTX_CYCLE, .phase = LINK_PHASE_NONE, .outputs = OUT(FILL_PUMP), .phase_seq = 1 };

	power_on();
	supervise(&rq, 11800);
	rq.ctx = CTX_CYCLE | CTX_HEAT;
	rq.outputs = OUT(WASH_PUMP) | OUT(HEATER);
	rq.phase_seq = 2;
	supervise(&rq, 2100);
	CHECK(sim.requested & OUT(HEATER));
	sense.temp_dc = 850;
	supervise(&rq, 10);
	CHECK_EQ(log_count(LINK_FAULT_OVERTEMP), 1);
	CHECK_EQ(sim.requested & OUT(HEATER), 0);
	safety_cycle_start();
	CHECK(!safety_heater_locked());
	rq = (struct cycle_req){ .ctx = CTX_CYCLE, .phase = LINK_PHASE_NONE, .outputs = OUT(FILL_PUMP), .phase_seq = 3 };
	supervise(&rq, 11800);
	rq.ctx = CTX_CYCLE | CTX_HEAT;
	rq.outputs = OUT(WASH_PUMP) | OUT(HEATER);
	rq.phase_seq = 4;
	supervise(&rq, 2100);
	CHECK_EQ(sim.requested & OUT(HEATER), 0);
	sense.temp_dc = 740;
	supervise(&rq, 10);
	CHECK(sim.requested & OUT(HEATER));
}

// Supervisor alone, with requests the cycle engine never makes
TEST(supervisor_filter)
{
	struct cycle_req rq = { .ctx = CTX_CYCLE, .phase = LINK_PHASE_NONE };

	power_on();
	rq.outputs = OUT(DRAIN_PUMP) | OUT(FILL_PUMP);
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, OUT(DRAIN_PUMP));
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 1);

	rq.outputs = OUT(DOSE_DETERGENT) | OUT(DOSE_RINSE) | OUT(FILL_PUMP);
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, OUT(FILL_PUMP));
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 2);

	rq.outputs = OUT(INLET_VALVE) | OUT(WASH_PUMP) | OUT(DOSE_RINSE);
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP) | OUT(DOSE_RINSE));
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 3);

	// heater: no water in the tub
	rq.ctx = CTX_CYCLE | CTX_HEAT;
	rq.outputs = OUT(WASH_PUMP) | OUT(HEATER);
	supervise(&rq, 5000);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP));

	// fill phase too short, then a completed fill
	rq.ctx = CTX_CYCLE;
	rq.outputs = OUT(FILL_PUMP);
	rq.phase_seq = 1;
	supervise(&rq, 11600);
	rq.outputs = OUT(WASH_PUMP) | OUT(HEATER);
	rq.ctx = CTX_CYCLE | CTX_HEAT;
	rq.phase_seq = 2;
	supervise(&rq, 5000);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP));
	rq.ctx = CTX_CYCLE;
	rq.outputs = OUT(FILL_PUMP);
	rq.phase_seq = 3;
	supervise(&rq, 11800);

	// heater after 2 s wash pump in the phase, not in service context or without heat permission
	rq.outputs = OUT(WASH_PUMP) | OUT(HEATER);
	rq.phase_seq = 4;
	supervise(&rq, 2000);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP));
	rq.ctx = CTX_CYCLE | CTX_HEAT | CTX_SERVICE;
	supervise(&rq, 1000);
	CHECK_EQ(sim.requested & OUT(HEATER), 0);
	rq.ctx = CTX_CYCLE;
	supervise(&rq, 1000);
	CHECK_EQ(sim.requested & OUT(HEATER), 0);
	rq.ctx = CTX_CYCLE | CTX_HEAT;
	supervise(&rq, 10);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP) | OUT(HEATER));

	// primed pump may pause; a new phase needs priming again
	rq.outputs = OUT(HEATER);
	supervise(&rq, 2000);
	CHECK_EQ(sim.requested, OUT(HEATER));
	rq.phase_seq = 5;
	supervise(&rq, 3000);
	CHECK_EQ(sim.requested, 0);
	rq.outputs = OUT(WASH_PUMP) | OUT(HEATER);
	supervise(&rq, 1990);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP));
	supervise(&rq, 20);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP) | OUT(HEATER));

	// drain removes the water
	rq.outputs = OUT(DRAIN_PUMP);
	supervise(&rq, 10);
	rq.outputs = OUT(WASH_PUMP) | OUT(HEATER);
	supervise(&rq, 3000);
	CHECK_EQ(sim.requested, OUT(WASH_PUMP));

	rq.ctx = 0;
	rq.outputs = 0xff;
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, OUT(DOOR_RELEASE));
	supervise(&rq, 1500);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(log_count(LINK_FAULT_DOOR_RELEASE), 1);

	rq.ctx = CTX_CYCLE | CTX_VALVE;
	rq.outputs = OUT(INLET_VALVE);
	sense.tank_full = false;
	supervise(&rq, 60000);
	CHECK_EQ(sim.requested, OUT(INLET_VALVE));
	// a pause does not restart the valve time
	rq.ctx = 0;
	rq.outputs = 0;
	supervise(&rq, 5000);
	rq.ctx = CTX_CYCLE | CTX_VALVE;
	rq.outputs = OUT(INLET_VALVE);
	supervise(&rq, 44900);
	CHECK_EQ(sim.requested, OUT(INLET_VALVE));
	supervise(&rq, 200);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(log_count(LINK_FAULT_VALVE_TIME), 1);
	// locked until the next phase
	rq.outputs = 0;
	supervise(&rq, 100);
	rq.outputs = OUT(INLET_VALVE);
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, 0);
	rq.phase_seq++;
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, OUT(INLET_VALVE));
	rq.outputs = 0;
	supervise(&rq, 10);

	rq.ctx = CTX_SERVICE;
	rq.outputs = OUT(DOSE_RINSE);
	supervise(&rq, 5000);
	CHECK_EQ(sim.requested, OUT(DOSE_RINSE));
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, 0);
}

TEST(uv_supervisor)
{
	struct cycle_req rq = { .ctx = CTX_CYCLE, .phase = LINK_PHASE_NONE };

	power_on();
	rq.outputs = OUT(UV_LAMP);
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 1);

	rq.ctx = CTX_CYCLE | CTX_UV;
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, OUT(UV_LAMP));
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 1);

	// with the loads of a wash, never with the door release
	rq.outputs = OUT(UV_LAMP) | OUT(WASH_PUMP);
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, OUT(UV_LAMP) | OUT(WASH_PUMP));
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 1);
	rq.outputs = OUT(UV_LAMP) | OUT(DOOR_RELEASE);
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, OUT(DOOR_RELEASE));
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 2);
	rq.ctx = CTX_SERVICE;
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, OUT(DOOR_RELEASE));

	rq.ctx = 0;
	rq.outputs = OUT(UV_LAMP);
	supervise(&rq, 100);
	CHECK_EQ(sim.requested, 0);
}

// Cycle engine stuck in the UV phase: the supervisor turns the lamp off 10 s after the nominal time
TEST(uv_overrun)
{
	power_on();
	sim.uv_detect_low = true;
	run_ms(100);
	CHECK_EQ(start_recipe(LINK_RCP_UV_20, LINK_FILL_NV, 0), LINK_RES_OK);
	run_ms(1000);
	core_inject.phase_clock_stall = true;
	core_inject.ignore_phase_end = true;
	run_ms(1209900);
	CHECK_EQ(sim.requested, OUT(UV_LAMP));
	run_ms(200);
	CHECK_EQ(status_now().phase, 0);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(status_now().fault, LINK_FAULT_PHASE_TIME);
	CHECK_EQ(log_count(LINK_FAULT_OUTPUTS), 0);
	run_ms(600000);
	CHECK_EQ(sim.requested, 0);
}

// The same limit in a wash with LINK_START_UV: only the lamp goes off
TEST(uv_wash_overrun)
{
	power_on();
	sim.uv_detect_low = true;
	run_ms(100);
	CHECK_EQ(start_recipe(LINK_RCP_GLASS, LINK_FILL_NV, LINK_START_UV), LINK_RES_OK);
	CHECK(run_until_phase(5, 1000, 700000));
	CHECK(sim.requested & OUT(UV_LAMP));
	core_inject.phase_clock_stall = true;
	core_inject.ignore_phase_end = true;
	run_ms(249000);
	CHECK(sim.requested & OUT(UV_LAMP));
	run_ms(1500);
	CHECK_EQ(status_now().phase, 5);
	CHECK_EQ(sim.requested & (OUT(UV_LAMP) | OUT(WASH_PUMP)), OUT(WASH_PUMP));
	CHECK_EQ(status_now().fault, LINK_FAULT_PHASE_TIME);
}

// Output test: at most 5 s, ended by a door release or the door
TEST(uv_service)
{
	power_on();
	run_ms(500);
	service(LINK_OUT_UV_LAMP, 5000);
	run_ms(6000);
	CHECK_NEAR(sim.on_ms[LINK_OUT_UV_LAMP], 5000, 30);
	run_ms(30000);

	service(LINK_OUT_UV_LAMP, 5000);
	run_ms(1000);
	CHECK_EQ(sim.requested, OUT(UV_LAMP));
	door_release(600);
	CHECK_EQ(sim.requested, OUT(DOOR_RELEASE));
	run_ms(1000);
	CHECK_EQ(sim.requested, 0);
	run_ms(30000);

	service(LINK_OUT_UV_LAMP, 5000);
	run_ms(1000);
	CHECK_EQ(sim.requested, OUT(UV_LAMP));
	sim.door_open = true;
	run_ms(1);
	CHECK_EQ(sim.requested, 0);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);
}

static void expect_chime(uint32_t t0)
{
	static const uint16_t hz[] = { 1568, 2093, 2637, 0 };

	CHECK_EQ(sim.buzzer_calls, 4);
	for (unsigned i = 0; i < 4; i++) {
		CHECK_EQ(sim.buzzer_log[i].hz, hz[i]);
		CHECK_EQ(sim.buzzer_log[i].at - t0, 120 * i);
	}
	sim.buzzer_calls = 0;
}

static void tank_rise(void)
{
	sim.tank_l = 2.0;
	run_ms(600);
	sim.tank_l = 5.0;
}

// Float rise without a link plays the chime after the debounce, in any state, at most once per 10 s
TEST(tank_chime)
{
	struct link_frame r;
	uint32_t t0;

	power_on();
	run_ms(100);
	CHECK_EQ(sim.buzzer_calls, 0);
	tank_rise();
	run_ms(400);
	CHECK_EQ(sim.buzzer_calls, 0);
	run_ms(200);
	CHECK_EQ(sim.buzzer_calls, 1);
	t0 = sim.buzzer_log[0].at;
	CHECK_NEAR(t0 - (sim.now - 600), 500, 10);
	run_ms(1000);
	expect_chime(t0);

	tank_rise();
	run_ms(1000);
	CHECK_EQ(sim.buzzer_calls, 0);

	run_ms(8000);
	sim.door_open = true;
	tank_rise();
	run_ms(600);
	CHECK_EQ(sim.buzzer_calls, 1);
	t0 = sim.buzzer_log[0].at;
	run_ms(1000);
	expect_chime(t0);
	sim.door_open = false;

	run_ms(10000);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_YV, 0), LINK_RES_OK);
	sim.ntc_override_mv = 0;
	run_ms(1500);
	CHECK_EQ(status_now().fault, LINK_FAULT_NTC_OPEN);
	run_ms(12000);
	sim.buzzer_calls = 0;
	CHECK(link_request(LINK_STATUS_REQ, NULL, 0, &r));
	tank_rise();
	run_ms(600);
	CHECK_EQ(sim.buzzer_calls, 0);

	run_ms(12000);
	tank_rise();
	run_ms(600);
	CHECK_EQ(sim.buzzer_calls, 1);
	CHECK_EQ(sim.buzzer_log[0].hz, 1568);
}

// Fault beep only without a link
TEST(fault_beep)
{
	struct link_frame r;

	power_on();
	sim.ntc_override_mv = 0;
	run_ms(1600);
	CHECK_EQ(status_now().fault, LINK_FAULT_NTC_OPEN);
	CHECK_EQ(sim.buzzer_calls, 1);
	CHECK_EQ(sim.buzzer_log[0].hz, 2000);

	power_on();
	sim.buzzer_calls = 0;
	sim.ntc_override_mv = 0;
	run_ms(1000);
	CHECK(link_request(LINK_STATUS_REQ, NULL, 0, &r));
	run_ms(600);
	CHECK_EQ(status_now().fault, LINK_FAULT_NTC_OPEN);
	CHECK_EQ(sim.buzzer_calls, 0);
}

static void expect_dose_mark(unsigned i, uint8_t out, bool on)
{
	CHECK_EQ(sim.dose_mark[i].out, out);
	CHECK_EQ(sim.dose_mark[i].on, on);
}

// Every dosing switch is marked once, before the output changes, in service and in a cycle
TEST(dose_switch_mark)
{
	struct link_service sv = { .output = LINK_OUT_DOSE_DETERGENT, .ms = 1000 };
	uint8_t p[8];

	power_on();
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_OK);
	run_ms(1500);
	CHECK_EQ(sim.dose_marks, 2);
	expect_dose_mark(0, HW_OUT_DOSE_DETERGENT, true);
	expect_dose_mark(1, HW_OUT_DOSE_DETERGENT, false);
	CHECK_NEAR(sim.dose_mark[1].at - sim.dose_mark[0].at, 1000, 10);

	sv = (struct link_service){ LINK_OUT_WASH_PUMP, 500 };
	CHECK_EQ(link_cmd(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p)), LINK_RES_OK);
	run_ms(1000);
	CHECK_EQ(sim.dose_marks, 2);

	sim.dose_marks = 0;
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK(run_until_phase(3, 0, 3600000));
	CHECK_EQ(sim.dose_marks, 2);
	expect_dose_mark(0, HW_OUT_DOSE_DETERGENT, true);
	expect_dose_mark(1, HW_OUT_DOSE_DETERGENT, false);
	CHECK_NEAR(sim.dose_mark[1].at - sim.dose_mark[0].at, 3400, 20);

	CHECK(run_until_phase(11, 0, 3600000));
	run_ms(300);
	CHECK_EQ(sim.dose_marks, 3);
	expect_dose_mark(2, HW_OUT_DOSE_RINSE, true);
	sim.door_open = true;
	run_ms(10);
	CHECK_EQ(sim.dose_marks, 4);
	expect_dose_mark(3, HW_OUT_DOSE_RINSE, false);
}
