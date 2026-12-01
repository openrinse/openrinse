#include "core.h"

#include <string.h>

#include "core_priv.h"
#include "cycle.h"
#include "evlog.h"
#include "hw.h"
#include "link_server.h"
#include "safety.h"

#define SAME_OUTPUT(o)		((int)HW_OUT_##o == (int)LINK_OUT_##o)

_Static_assert(SAME_OUTPUT(HEATER) && SAME_OUTPUT(WASH_PUMP) && SAME_OUTPUT(DRAIN_PUMP) && SAME_OUTPUT(FILL_PUMP) &&
	       SAME_OUTPUT(INLET_VALVE) && SAME_OUTPUT(DOSE_DETERGENT) && SAME_OUTPUT(DOSE_RINSE) &&
	       SAME_OUTPUT(DOOR_RELEASE) && SAME_OUTPUT(COUNT), "hw_output and link_output differ");

#define MODULE_DEADLINE_MS	100u
#define LOOP_MAX_MS		100u
#define DOOR_CLOSE_MS		200u
#define TANK_DEBOUNCE_MS	500u
#define AUX_DEBOUNCE_MS		300u
// Dosing pump sense (PB6 detergent, PB7 rinse aid): low while the pump runs (measured)
#define AUX_DOSE_DETERGENT	0x01
#define AUX_DOSE_RINSE		0x02
#define NTC_GRACE_MS		1000u	// hw reports 0 mV until the first conversion set
#define NTC_FAULT_MS		500u
#define NTC_BAD_WEIGHT		4u	// valid time pays bad time back at 1/4: intermittent readings also fault
#define CHIME_REPEAT_MS		10000u

#define LED_CHANNELS		3
#define LED_COLOURS_MAX		(HW_LED_RED | HW_LED_GREEN | HW_LED_BLUE)

struct sense sense;

#ifdef CORE_TEST
struct core_inject core_inject;
#endif

struct note {
	uint16_t hz;
	uint16_t ms;
};

static const struct note fault_beep[] = { { 2000, 500 } };
static const struct note tank_chime[] = { { 1568, 120 }, { 2093, 120 }, { 2637, 120 } };

struct led {
	uint8_t target[LED_CHANNELS];
	uint8_t from[LED_CHANNELS];
	uint8_t shown[LED_CHANNELS];
	uint32_t fade_start;
	uint16_t fade_ms;
};

struct debounce {
	bool state;
	bool raw;
	uint32_t since;
};

static struct {
	enum hw_reset_cause reset_cause;
	uint8_t clock;
	uint32_t init_ms;
	uint32_t last_poll;
	bool loop_overrun;
	bool stall;
	uint32_t stamp[MOD_COUNT];

	uint32_t door_closed_since;
	bool door_closed;
	struct debounce tank;
	struct debounce aux;
	uint32_t ntc_last;
	uint32_t ntc_bad;
	bool ntc_fault_raised;

	uint8_t fault;
	bool interrupted;
	const struct note *sound;
	uint8_t sound_len;
	uint8_t note;
	uint32_t note_left;
	bool chimed;
	uint32_t chime_at;
	uint8_t led_mode;
	uint8_t led_level[LED_CHANNELS];	// fixed colour
	uint8_t led_brightness;
	uint16_t led_fade_ms;
	struct led led;
} core;

static bool debounce(struct debounce *d, bool raw, uint32_t ms)
{
	if (raw != d->raw) {
		d->raw = raw;
		d->since = sense.now;
	} else if (raw != d->state && sense.now - d->since >= ms) {
		d->state = raw;
	}
	return d->state;
}

static void sound_play(const struct note *n, uint8_t len)
{
	core.sound = n;
	core.sound_len = len;
	core.note = 0;
	core.note_left = n[0].ms;
	hw_buzzer(n[0].hz);
}

static void sound_poll(uint32_t dt)
{
	if (!core.sound)
		return;
	if (core.note_left > dt) {
		core.note_left -= dt;
		return;
	}
	if (++core.note >= core.sound_len) {
		core.sound = NULL;
		hw_buzzer(0);
		return;
	}
	core.note_left = core.sound[core.note].ms;
	hw_buzzer(core.sound[core.note].hz);
}

static void tank_full_chime(void)
{
	if (core.sound == fault_beep || (core.chimed && sense.now - core.chime_at < CHIME_REPEAT_MS))
		return;
	core.chimed = true;
	core.chime_at = sense.now;
	sound_play(tank_chime, sizeof(tank_chime) / sizeof(tank_chime[0]));
}

static void door_update(bool open)
{
	if (open) {
		core.door_closed = false;
		sense.door_open = true;
		return;
	}
	if (!core.door_closed) {
		core.door_closed = true;
		core.door_closed_since = sense.now;
	}
	if (sense.door_open)
		sense.door_open = sense.now - core.door_closed_since < DOOR_CLOSE_MS;
	if (!sense.door_open)
		hw_door_rearm();
}

static void ntc_update(uint16_t mv)
{
	uint32_t dt = sense.now - core.ntc_last;
	int16_t t = 0;

	core.ntc_last = sense.now;
	sense.ntc_mv = mv;
	sense.ntc = ntc_convert(mv, &t);
	if (sense.ntc == NTC_OK) {
		sense.temp_dc = t;
		core.ntc_bad -= core.ntc_bad < dt ? core.ntc_bad : dt;
		if (!core.ntc_bad)
			core.ntc_fault_raised = false;
		return;
	}
	if (sense.now - core.init_ms < NTC_GRACE_MS)
		return;
	if (core.ntc_bad < NTC_FAULT_MS * NTC_BAD_WEIGHT)
		core.ntc_bad += dt * NTC_BAD_WEIGHT;
	if (!core.ntc_fault_raised && core.ntc_bad >= NTC_FAULT_MS * NTC_BAD_WEIGHT) {
		static const uint8_t code[] = {
			[NTC_OPEN] = LINK_FAULT_NTC_OPEN,
			[NTC_SHORT] = LINK_FAULT_NTC_SHORT,
			[NTC_RANGE] = LINK_FAULT_NTC_RANGE,
		};

		core.ntc_fault_raised = true;
		fault_raise(code[sense.ntc], mv, 0);
	}
}

static uint8_t aux_expected(uint16_t outputs)
{
	uint8_t aux = AUX_DOSE_DETERGENT | AUX_DOSE_RINSE;

	if (outputs & HW_OUT_BIT(HW_OUT_DOSE_DETERGENT))
		aux &= ~AUX_DOSE_DETERGENT;
	if (outputs & HW_OUT_BIT(HW_OUT_DOSE_RINSE))
		aux &= ~AUX_DOSE_RINSE;
	return aux;
}

static void inputs_poll(void)
{
	struct hw_inputs in;
	bool aux_fault;
	bool tank_was_full = sense.tank_full;

	hw_inputs_read(&in);
	door_update(in.door_open);
	sense.tank_full = debounce(&core.tank, in.tank_full, TANK_DEBOUNCE_MS);
	if (sense.tank_full && !tank_was_full)
		tank_full_chime();
	sense.uv_detect_low = in.uv_detect_low;
	sense.aux = in.aux;
	aux_fault = debounce(&core.aux, (in.aux & (AUX_DOSE_DETERGENT | AUX_DOSE_RINSE)) != aux_expected(hw_outputs_state()), AUX_DEBOUNCE_MS);
	if (aux_fault && !sense.aux_fault)
		fault_raise(LINK_FAULT_AUX_INPUT, in.aux, 0);
	sense.aux_fault = aux_fault;
	ntc_update(in.ntc_mv);
}

static void inputs_init(void)
{
	struct hw_inputs in;

	hw_inputs_read(&in);
	core.door_closed = !in.door_open;
	core.door_closed_since = sense.now - DOOR_CLOSE_MS;
	sense.door_open = in.door_open;
	core.tank.state = core.tank.raw = in.tank_full;
	sense.tank_full = in.tank_full;
	core.aux.state = core.aux.raw = false;
	sense.aux = in.aux;
	ntc_update(in.ntc_mv);
}

static void cycle_module(void)
{
	cycle_poll();
}

static void safety_module(void)
{
	safety_poll(cycle_request());
}

static const uint8_t led_white[LED_CHANNELS] = { 255, 255, 255 };
static const uint8_t led_yellow[LED_CHANNELS] = { 255, 255, 0 };
static const uint8_t led_cyan[LED_CHANNELS] = { 0, 255, 255 };
static const uint8_t led_red[LED_CHANNELS] = { 255, 0, 0 };

static const uint8_t *led_colour(void)
{
	if (core.led_mode == LINK_LED_FIXED)
		return core.led_level;
	switch (cycle_state()) {
	case LINK_ST_IDLE:
		return led_white;
	case LINK_ST_PAUSED:
		return led_yellow;
	default:
		return led_cyan;
	}
}

static void led_target(const uint8_t *colour, uint8_t brightness, uint16_t fade_ms)
{
	struct led *l = &core.led;
	uint8_t t[LED_CHANNELS];

	for (int i = 0; i < LED_CHANNELS; i++)
		t[i] = (uint8_t)(colour[i] * brightness / HW_LED_FULL);
	if (!memcmp(t, l->target, sizeof(t)))
		return;
	memcpy(l->target, t, sizeof(t));
	memcpy(l->from, l->shown, sizeof(t));
	l->fade_start = sense.now;
	l->fade_ms = fade_ms;
}

static uint8_t led_step(uint8_t from, uint8_t to, uint32_t elapsed, uint16_t fade_ms)
{
	if (elapsed >= fade_ms)
		return to;
	return (uint8_t)(from + ((int32_t)to - from) * (int32_t)elapsed / fade_ms);
}

static void led_poll(void)
{
	struct led *l = &core.led;
	uint8_t level[LED_CHANNELS];
	uint32_t elapsed;

	if (core.fault)
		led_target(led_red, HW_LED_FULL, 0);
	else
		led_target(led_colour(), core.led_brightness, core.led_fade_ms);
	elapsed = sense.now - l->fade_start;
	if (elapsed >= l->fade_ms)
		l->fade_ms = 0;
	for (int i = 0; i < LED_CHANNELS; i++)
		level[i] = led_step(l->from[i], l->target[i], elapsed, l->fade_ms);
	if (memcmp(level, l->shown, sizeof(level))) {
		memcpy(l->shown, level, sizeof(level));
		hw_led_level(level[0], level[1], level[2]);
	}
}

static void run(enum core_module m, void (*fn)(void))
{
	if (INJECTED(stall_mask) & BIT(m))
		return;
	fn();
	core.stamp[m] = sense.now;
}

void fault_raise(uint8_t code, uint16_t a, uint16_t b)
{
	evlog_add(code, a, b);
	core.fault = code;
	sound_play(fault_beep, 1);
	cycle_on_fault(code);
}

uint8_t fault_active(void)
{
	return core.fault;
}

void fault_clear(void)
{
	core.fault = LINK_FAULT_NONE;
	core.interrupted = false;
}

void core_status(struct link_status *st)
{
	memset(st, 0, sizeof(*st));
	cycle_status(st);
	st->temp_dc = sense.ntc == NTC_OK ? sense.temp_dc : LINK_TEMP_INVALID;
	st->inputs = (sense.door_open ? LINK_IN_DOOR_OPEN : 0) | (sense.tank_full ? LINK_IN_TANK_FULL : 0) |
		     (sense.aux & 0x1 ? LINK_IN_DET_SENSE : 0) | (sense.aux & 0x2 ? LINK_IN_RINSE_SENSE : 0) |
		     (sense.uv_detect_low ? LINK_IN_UV_LOW : 0);
	st->outputs = safety_applied();
	st->fault = core.fault;
	st->flags |= core.interrupted ? LINK_FL_INTERRUPTED : 0;
	st->flags |= safety_heater_locked() ? LINK_FL_HEATER_LOCK : 0;
	st->flags |= sense.ntc == NTC_OK ? LINK_FL_NTC_VALID : 0;
	st->log_head = evlog_head();
}

void core_info(struct link_info *info)
{
	memset(info, 0, sizeof(*info));
	info->fw_major = FW_VERSION_MAJOR;
	info->fw_minor = FW_VERSION_MINOR;
	info->fw_patch = FW_VERSION_PATCH;
	info->proto = LINK_PROTO;
	info->build_id = OPENRINSE_BUILD_ID;
	info->reset_cause = (uint8_t)core.reset_cause;
	info->boot_count = evlog_boot();
	info->uptime_ms = sense.now;
	info->caps = LINK_CAP_LED_LEVEL | LINK_CAP_DOSE_SENSE | LINK_CAP_UPLOAD | LINK_CAP_DOSED | LINK_CAP_LED_RGB |
		      LINK_CAP_DOSE_COAST;
	info->mcu_id = hw_mcu_id();
	info->flash_kb = hw_flash_kb();
}

uint8_t core_debug(uint8_t op)
{
	if (op != LINK_DBG_STALL)
		return LINK_RES_BAD_PARAM;
	if (cycle_state() != LINK_ST_IDLE)
		return LINK_RES_BAD_STATE;
	core.stall = true;
	return LINK_RES_OK;
}

uint8_t core_led(const struct link_led *led)
{
	static const uint8_t bit[LED_CHANNELS] = { HW_LED_RED, HW_LED_GREEN, HW_LED_BLUE };

	if (led->mode > LINK_LED_FIXED || led->rgb > LED_COLOURS_MAX)
		return LINK_RES_BAD_PARAM;
	core.led_mode = led->mode;
	for (int i = 0; i < LED_CHANNELS; i++)
		core.led_level[i] = led->levels ? led->level[i] : hw_led_bit_level(led->rgb, bit[i], HW_LED_FULL);
	core.led_brightness = led->brightness;
	core.led_fade_ms = led->fade_ms;
	return LINK_RES_OK;
}

void core_init(void)
{
	uint8_t recipe;
	uint8_t phase;

	memset(&core, 0, sizeof(core));
	memset(&sense, 0, sizeof(sense));
	sense.now = hw_millis();
	core.init_ms = sense.now;
	core.ntc_last = sense.now;
	core.last_poll = sense.now;
	core.led_brightness = LINK_LED_FULL;
	hw_led_level(0, 0, 0);
	core.reset_cause = hw_reset_cause();
	for (int m = 0; m < MOD_COUNT; m++)
		core.stamp[m] = sense.now;

	evlog_init(core.reset_cause);
	inputs_init();
	cycle_init();
	safety_init();
	lsrv_init();

	if (core.reset_cause == HW_RESET_IWDG)
		fault_raise(LINK_FAULT_WATCHDOG, 0, 0);
	if (evlog_cycle_interrupted(&recipe, &phase)) {
		fault_raise(LINK_FAULT_INTERRUPTED, recipe, phase);
		core.interrupted = true;
	}
	led_poll();
}

static void clock_check(void)
{
	uint8_t c = hw_clock_source();

	if (c != core.clock) {
		core.clock = c;
		evlog_add(LINK_EV_CLOCK, c, 0);
	}
}

static void coast_poll(void)
{
	struct hw_coast co;

	for (unsigned p = 0; p < 2; p++) {
		if (!hw_coast_take(p, &co))
			continue;
		evlog_add(LINK_EV_DOSE_COAST,
			  (uint16_t)(p << 15 | (co.incomplete ? 1u << 14 : 0) | (co.edges < 0x3fff ? co.edges : 0x3fff)),
			  (uint16_t)(co.last_us / 100u < 0xffff ? co.last_us / 100u : 0xffff));
	}
}

void core_poll(void)
{
	uint32_t now = hw_millis();
	uint32_t dt = now - core.last_poll;

	if (core.stall) {
		hw_outputs_apply(0);
#ifndef CORE_TEST
		for (;;)
			;
#endif
		return;
	}
	if (dt > LOOP_MAX_MS)
		core.loop_overrun = true;
	core.last_poll = now;
	sense.now = now;
	sound_poll(dt);

	clock_check();
	run(MOD_INPUTS, inputs_poll);
	run(MOD_LINK, lsrv_poll);
	run(MOD_CYCLE, cycle_module);
	run(MOD_SAFETY, safety_module);
	coast_poll();
	led_poll();
}

bool core_alive(void)
{
	uint32_t now = hw_millis();

	if (core.loop_overrun || core.stall)
		return false;
	for (int m = 0; m < MOD_COUNT; m++)
		if (now - core.stamp[m] > MODULE_DEADLINE_MS)
			return false;
	return true;
}
