// Host implementation of hw.h: controllable time and inputs, simple water and thermal model.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hw.h"

#define SIM_LINK_BUF		4096
#define SIM_BUZZER_LOG		16
#define SIM_DOSE_MARKS		16

struct sim {
	uint32_t now;
	enum hw_reset_cause reset_cause;

	bool door_open;
	uint8_t clock;
	uint8_t aux;
	bool uv_detect_low;
	int ntc_override_mv;		// < 0: from model

	// model
	double tank_l;
	double tank_cap_l;
	double float_l;			// float high at or above this tank level
	double tub_l;
	double temp_c;			// tub water
	double tank_temp_c;
	double ambient_c;
	double extra_mass_kg;		// thermal mass besides the water
	double loss_per_s;		// fraction of (T - ambient) lost per second
	double fill_lps;
	double drain_lps;
	double valve_lps;
	bool heater_broken;

	// outputs
	bool dose_feedback_broken;	// dosing pump sense does not follow the pumps
	uint16_t requested;		// last mask from hw_outputs_apply
	uint16_t effective;		// after the door reed contact
	uint32_t on_ms[HW_OUT_COUNT];
	uint32_t apply_calls;

	// invariant monitor
	uint32_t violations;
	uint32_t dry_heat_ms;

	uint8_t led;			// channels with level > 0 as HW_LED_RED/GREEN/BLUE bits
	uint8_t led_level[3];		// red, green, blue
	struct {
		uint32_t at;
		uint8_t out;
		bool on;
	} dose_mark[SIM_DOSE_MARKS];	// hw_dose_switching() calls since dose_marks was cleared
	unsigned dose_marks;
	struct hw_coast coast[2];	// returned once by hw_coast_take() while coast_ready is set
	bool coast_ready[2];

	uint16_t buzzer_hz;
	struct {
		uint32_t at;
		uint16_t hz;
	} buzzer_log[SIM_BUZZER_LOG];	// hw_buzzer() calls since buzzer_calls was cleared
	unsigned buzzer_calls;
	uint32_t kicks;

	uint8_t rx[SIM_LINK_BUF];
	size_t rx_len;
	size_t rx_pos;
	uint8_t tx[SIM_LINK_BUF];
	size_t tx_len;

	uint8_t eeprom[256];
	bool cart_present;
	uint32_t eeprom_writes;
};

extern struct sim sim;

void sim_reset(void);
void sim_step(uint32_t ms);
uint16_t sim_mv_for_temp(double t);
bool sim_ntc_valid(void);
void sim_link_rx(const uint8_t *p, size_t n);
