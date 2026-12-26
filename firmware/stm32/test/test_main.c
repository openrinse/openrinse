#include <stdio.h>
#include <string.h>

#include "test.h"

#define TESTS(X)							\
	X(crc) X(cobs) X(msg_roundtrip) X(msg_bad_length) X(frame_corrupt) X(frame_truncated)		\
	X(frame_oversized) X(frame_version) X(wire_example) X(garbage_before_frame)								\
	X(daily_nv) X(daily_no_dose) X(daily_yv) X(tank_recipe) X(tank_full_latch) X(prefill_yv_timeout) X(start_delay) X(nv_water_alert) X(cancel_before_first_phase) X(dosed_flag) X(dose_scale) X(rinse_manual) X(nv_fill_float_drop) X(flush_empty_tank)		\
	X(door_every_phase) X(door_cancel_drain) X(cancel) X(pause_resume_user) X(link_loss)		\
	X(recipe_validation) X(stock_cycles) X(uv_cycle) X(uv_cancel) X(uv_wash) X(uv_wash_other_recipes) X(uv_wash_stop) X(eco_heat_once) X(prime_purge)	\
	X(phase_flag_validation) X(custom_presets)										\
	X(ntc_open) X(ntc_short) X(ntc_range) X(ntc_idle) X(ntc_conversion) X(overtemp_absolute)	\
	X(overtemp_bath) X(overtemp_idle) X(overtemp_setpoint) X(heater_no_water) X(heater_pulsed) X(heat_no_effect)		\
	X(tank_chime) X(fault_beep) X(phase_timeout) X(cycle_timeout) X(aux_input) X(dose_feedback) X(dose_switch_mark) X(output_combinations)		\
	X(service_output) X(service_chain) X(door_release_cmd) X(door_release_duty) X(overtemp_restart) X(ntc_intermittent) X(led_colour) X(led_fade) X(dose_coast_log) X(led_rgb) X(supervisor_filter) X(uv_supervisor) X(uv_overrun) X(uv_wash_overrun) X(uv_service) X(clock_event) X(core_alive) X(reset_in_cycle)		\
	X(server_messages) X(server_bad_frames) X(server_duplicate) X(server_cartridge) X(log_survives_reset)	\
	X(mqtt_discovery) X(mqtt_entities) X(mqtt_machine_state) X(mqtt_cycle_select) X(mqtt_setting_checks) X(dnd_valid) X(dnd_left)

#define DECLARE(name)	void test_##name(void);
TESTS(DECLARE)

#define ENTRY(name)	{ #name, test_##name },
static const struct {
	const char *name;
	void (*fn)(void);
} tests[] = { TESTS(ENTRY) };

static int failures;
static const char *current;

void test_fail(const char *file, int line, const char *expr)
{
	failures++;
	printf("    %s:%d: %s: CHECK(%s) failed\n", file, line, current, expr);
}

void test_fail_eq(const char *file, int line, const char *a, const char *b, long long va, long long vb)
{
	failures++;
	printf("    %s:%d: %s: %s == %lld, %s == %lld\n", file, line, current, a, va, b, vb);
}

int main(int argc, char **argv)
{
	int failed_tests = 0;
	int run = 0;

	for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
		int before = failures;

		if (argc > 1 && strcmp(argv[1], tests[i].name) != 0)
			continue;
		current = tests[i].name;
		step_ms = 10;
		sim_reset();
		tests[i].fn();
		CHECK_EQ(sim.violations, 0);
		run++;
		if (failures != before)
			failed_tests++;
		printf("%-24s %s\n", tests[i].name, failures == before ? "ok" : "FAIL");
	}
	printf("%d tests, %d failed\n", run, failed_tests);
	return failed_tests ? 1 : 0;
}
