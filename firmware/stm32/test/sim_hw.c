#include "sim_hw.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define HEATER_W		1035.0		// measured mains power
#define WATER_J_PER_KG_K	4186.0
#define HEAT_MIN_WATER_L	1.0
#define START_TIME		0xffff0000u	// hw_millis() wraps after 65 s

#define BIT(o)			(1u << (o))
#define REED_CUT		(BIT(HW_OUT_HEATER) | BIT(HW_OUT_WASH_PUMP) | BIT(HW_OUT_DRAIN_PUMP) | \
				 BIT(HW_OUT_INLET_VALVE))

struct sim sim;

void sim_reset(void)
{
	memset(&sim, 0, sizeof(sim));
	sim.now = START_TIME;
	sim.reset_cause = HW_RESET_POWER_ON;
	sim.aux = 0x3;
	sim.ntc_override_mv = -1;
	sim.tank_cap_l = 20.0;
	sim.tank_l = 18.0;
	sim.float_l = 4.0;
	sim.temp_c = 20.0;
	sim.tank_temp_c = 15.0;
	sim.ambient_c = 20.0;
	sim.extra_mass_kg = 2.0;
	sim.loss_per_s = 1.0 / 3000.0;
	sim.fill_lps = 0.12;
	sim.drain_lps = 0.3;
	sim.valve_lps = 0.1;
	sim.cart_present = true;
}

uint16_t sim_mv_for_temp(double t)
{
	double r = exp((136.0 - t) / 23.9);

	if (r <= 24.73)
		r = exp((157.0 - t) / 30.5);
	return (uint16_t)lround(3300.0 * 33.0 / (r + 33.0));
}

static uint16_t ntc_mv(void)
{
	return sim.ntc_override_mv >= 0 ? (uint16_t)sim.ntc_override_mv : sim_mv_for_temp(sim.temp_c);
}

bool sim_ntc_valid(void)
{
	uint16_t mv = ntc_mv();

	return mv >= sim_mv_for_temp(-10.0) && mv <= sim_mv_for_temp(95.0);
}

static void model(double dt)
{
	uint16_t e = sim.effective;
	double v;

	if ((e & BIT(HW_OUT_FILL_PUMP)) && sim.tank_l > 0) {
		v = sim.fill_lps * dt;
		if (v > sim.tank_l)
			v = sim.tank_l;
		sim.tank_l -= v;
		sim.temp_c = (sim.temp_c * sim.tub_l + sim.tank_temp_c * v) / (sim.tub_l + v);
		sim.tub_l += v;
	}
	if (e & BIT(HW_OUT_DRAIN_PUMP)) {
		sim.tub_l -= sim.drain_lps * dt;
		if (sim.tub_l < 0)
			sim.tub_l = 0;
	}
	if (e & BIT(HW_OUT_INLET_VALVE)) {
		sim.tank_l += sim.valve_lps * dt;
		if (sim.tank_l > sim.tank_cap_l)
			sim.tank_l = sim.tank_cap_l;
	}
	if (e & BIT(HW_OUT_HEATER)) {
		if (sim.tub_l < HEAT_MIN_WATER_L)
			sim.dry_heat_ms += (uint32_t)(dt * 1000.0);
		else if (!sim.heater_broken)
			sim.temp_c += HEATER_W * dt / (WATER_J_PER_KG_K * (sim.tub_l + sim.extra_mass_kg));
	}
	sim.temp_c -= (sim.temp_c - sim.ambient_c) * sim.loss_per_s * dt;
}

void sim_step(uint32_t ms)
{
	for (int o = 0; o < HW_OUT_COUNT; o++)
		if (sim.effective & BIT(o))
			sim.on_ms[o] += ms;
	model(ms / 1000.0);
	sim.now += ms;
}

void sim_link_rx(const uint8_t *p, size_t n)
{
	if (sim.rx_pos == sim.rx_len)
		sim.rx_pos = sim.rx_len = 0;
	if (sim.rx_len + n > sizeof(sim.rx))
		n = sizeof(sim.rx) - sim.rx_len;
	memcpy(&sim.rx[sim.rx_len], p, n);
	sim.rx_len += n;
}

void hw_init(void)
{
}

uint32_t hw_millis(void)
{
	return sim.now;
}

void hw_outputs_apply(uint16_t mask)
{
	uint16_t e = mask;

	if (sim.door_open)
		e &= (uint16_t)~REED_CUT;
	sim.requested = mask;
	sim.effective = e;
	sim.apply_calls++;
}

// The board door gate is not simulated; tests check that the core keeps outputs off with the door open
void hw_door_rearm(void)
{
}

uint16_t hw_outputs_state(void)
{
	return sim.effective;
}

void hw_inputs_read(struct hw_inputs *in)
{
	in->door_open = sim.door_open;
	in->tank_full = sim.tank_l >= sim.float_l;
	in->aux = sim.aux;
	if (!sim.dose_feedback_broken) {
		if (sim.effective & HW_OUT_BIT(HW_OUT_DOSE_DETERGENT))
			in->aux &= ~0x01;
		if (sim.effective & HW_OUT_BIT(HW_OUT_DOSE_RINSE))
			in->aux &= ~0x02;
	}
	in->uv_detect_low = sim.uv_detect_low;
	in->ntc_mv = ntc_mv();
}

bool hw_coast_take(unsigned pump, struct hw_coast *c)
{
	if (!sim.coast_ready[pump])
		return false;
	sim.coast_ready[pump] = false;
	*c = sim.coast[pump];
	return true;
}

void hw_dose_switching(enum hw_output out, bool on)
{
	if (sim.dose_marks < SIM_DOSE_MARKS) {
		sim.dose_mark[sim.dose_marks].at = sim.now;
		sim.dose_mark[sim.dose_marks].out = (uint8_t)out;
		sim.dose_mark[sim.dose_marks].on = on;
	}
	sim.dose_marks++;
	if ((sim.effective & HW_OUT_BIT(out)) == (on ? HW_OUT_BIT(out) : 0))
		sim.violations++;
}

void hw_led_level(uint8_t r, uint8_t g, uint8_t b)
{
	sim.led_level[0] = r;
	sim.led_level[1] = g;
	sim.led_level[2] = b;
	sim.led = (r ? HW_LED_RED : 0) | (g ? HW_LED_GREEN : 0) | (b ? HW_LED_BLUE : 0);
}

void hw_buzzer(uint16_t hz)
{
	sim.buzzer_hz = hz;
	if (sim.buzzer_calls < SIM_BUZZER_LOG) {
		sim.buzzer_log[sim.buzzer_calls].at = sim.now;
		sim.buzzer_log[sim.buzzer_calls].hz = hz;
	}
	sim.buzzer_calls++;
}

size_t hw_link_read(uint8_t *buf, size_t max)
{
	size_t n = sim.rx_len - sim.rx_pos;

	if (n > max)
		n = max;
	memcpy(buf, &sim.rx[sim.rx_pos], n);
	sim.rx_pos += n;
	return n;
}

bool hw_link_write(const uint8_t *buf, size_t len)
{
	if (sim.tx_len + len > sizeof(sim.tx))
		return false;
	memcpy(&sim.tx[sim.tx_len], buf, len);
	sim.tx_len += len;
	return true;
}

void hw_debug_write(const char *s, size_t len)
{
	(void)s;
	(void)len;
}

bool hw_eeprom_read(uint8_t addr, uint8_t *buf, size_t len)
{
	if (!sim.cart_present || addr + len > sizeof(sim.eeprom))
		return false;
	memcpy(buf, &sim.eeprom[addr], len);
	return true;
}

bool hw_eeprom_write(uint8_t addr, const uint8_t *buf, size_t len)
{
	if (!sim.cart_present || addr + len > sizeof(sim.eeprom))
		return false;
	memcpy(&sim.eeprom[addr], buf, len);
	sim.eeprom_writes++;
	return true;
}

uint8_t hw_clock_source(void)
{
	return sim.clock;
}

uint16_t hw_mcu_id(void)
{
	return 0x440;
}

uint16_t hw_flash_kb(void)
{
	return 64;
}

uint32_t hw_image_crc(void)
{
	return 0x4f524952;
}

enum hw_reset_cause hw_reset_cause(void)
{
	return sim.reset_cause;
}

void hw_watchdog_kick(void)
{
	sim.kicks++;
}

