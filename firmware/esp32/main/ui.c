// Device UI: tick, navigation, screen selection, device commands, standby
#include <stdio.h>

#include "esp_lvgl_port.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"

#include "app.h"
#include "cart.h"
#include "commands.h"
#include "link_master.h"
#include "settings.h"
#include "stm32_update.h"
#include "update.h"
#include "ui.h"
#include "ui/display.h"
#include "ui/input.h"
#include "ui/layout.h"
#include "ui/lights.h"
#include "ui/screen.h"
#include "ui/sound.h"

#define TICK_MS			100
#define NAV_DEPTH		4

enum standby { SB_AWAKE, SB_FADING, SB_DARK };

// Selection order
static const struct screen *const state_screens[] = {
	&scr_update, &scr_confirm, &scr_link, &scr_end, &scr_fault, &scr_pump, &scr_paused, &scr_running,
};

// LVGL task only
static const struct screen *nav[NAV_DEPTH] = { &scr_idle };
static uint8_t nav_depth;
static const struct screen *shown;
static struct app_state st;		// static: too large for the LVGL task stack
static struct cmd_done done;		// last device command
static uint32_t pend_ticket;
static uint8_t pend_type;
static uint32_t inputs_seen;
static int64_t fade_end_us;

static volatile bool alive;
static bool remote_key;
static volatile enum standby standby;
static volatile bool standby_req, wake_req, pattern_req;
static volatile bool standby_allowed;

// ---- navigation ----

void nav_push(const struct screen *scr)
{
	if (nav_depth + 1 >= NAV_DEPTH)
		return;
	nav[++nav_depth] = scr;
	if (scr->enter)
		scr->enter();
}

void nav_pop(void)
{
	if (nav_depth)
		nav_depth--;
}

void nav_home(void)
{
	nav_depth = 0;
	scr_idle.enter();
}

bool list_step(uint8_t *sel, uint8_t key, uint8_t n)
{
	if (key == KEY_PREV) {
		if (*sel)
			(*sel)--;
		else
			nav_pop();
		return true;
	}
	if (key == KEY_NEXT) {
		if (*sel + 1 < n)
			(*sel)++;
		return true;
	}
	return false;
}

int option_key(uint8_t *sel, uint8_t key)
{
	if (key == KEY_PREV || key == KEY_NEXT)
		*sel = key == KEY_NEXT;
	return key == KEY_OK ? *sel : -1;
}

unsigned visible_count(void)
{
	unsigned n = 0;

	for (uint8_t i = 0; i < CYC_COUNT; i++)
		n += settings_cycle_visible(i);
	return n;
}

static const struct screen *select_screen(const struct app_state *s)
{
	for (size_t i = 0; i < sizeof(state_screens) / sizeof(state_screens[0]); i++)
		if (state_screens[i]->active(s))
			return state_screens[i];
	return nav[nav_depth];
}

static const struct screen *current(const struct app_state *s)
{
	const struct screen *scr = select_screen(s);

	if (scr != shown) {
		shown = scr;
		if (scr->active && scr->enter)
			scr->enter();
	}
	return scr;
}

static void track(const struct app_state *s)
{
	for (size_t i = 0; i < sizeof(state_screens) / sizeof(state_screens[0]); i++)
		if (state_screens[i]->track)
			state_screens[i]->track(s);
	if (s->link.status_valid && s->link.st.state != LINK_ST_IDLE)
		nav_home();
}

// ---- device commands ----

// Refused while a device command is pending: no double start, no cassette access during a start
static bool exclusive(uint8_t type)
{
	return type == CMD_START || type == CMD_CART_READ || type == CMD_CART_REWIND;
}

uint8_t ui_cmd_pending(void)
{
	return pend_ticket && (int32_t)(done.ticket - pend_ticket) < 0 ? pend_type : CMD_COUNT;
}

bool ui_cmd(const struct cmd_req *rq)
{
	uint32_t ticket;
	int res;

	if (exclusive(rq->type) && ui_cmd_pending() != CMD_COUNT) {
		lay_msg("%s", str(S_BUSY));
		return false;
	}
	res = cmd_submit(rq, CMD_SRC_DEVICE, &ticket);
	if (res == CMD_OK) {
		pend_ticket = ticket;
		pend_type = rq->type;
		return true;
	}
	if (res == CMD_ERR_BUSY)
		lay_msg("%s", str(S_BUSY));
	else
		lay_msg(str(S_REFUSED), cmd_res_str(res));
	return false;
}

bool ui_cmd_type(uint8_t type)
{
	struct cmd_req rq = { .type = type };

	return ui_cmd(&rq);
}

void start_cycle_now(const struct cycle_sel *sel)
{
	struct cmd_req rq = { .type = CMD_START, .start = { .sel = *sel, .fill = CMD_FILL_SETTING } };

	ui_cmd(&rq);
}

// The cassette is read again at start: a cassette inserted before OK is used
void start_cycle(const struct cycle_sel *sel, const struct app_state *s)
{
	if (cycle_get(sel->id)->dosing && s->cart_valid && s->cart.present && !s->cart.count) {
		scr_empty_set(sel);
		nav_push(&scr_empty);
	} else {
		start_cycle_now(sel);
	}
}

static void refused(const struct cmd_done *d)
{
	if (d->link_res != LINK_RES_OK)
		lay_msg(str(S_REFUSED), linkm_result_str(d->link_res));
	else
		lay_msg(str(S_REFUSED), cmd_res_str(d->res));
}

static void start_result(const struct cmd_done *d)
{
	const struct cart_start *cs = &d->start;

	if (d->res == CMD_ERR_CART)
		lay_msg(str(S_NOT_STARTED), cart_res_str(d->cart_res));
	else if (d->res != CMD_OK)
		refused(d);
	else if (cs->use == CART_USE_EMPTY && !cs->dosing)
		lay_msg("%s", str(S_CART_EMPTY));
	else if (cs->use == CART_USE_ABSENT && !cs->dosing)
		lay_msg("%s", str(S_CART_ABSENT));
	else if (cs->flags & LINK_START_PRIME)
		lay_msg("%s", str(S_CART_PRIME));
	else if (cs->flags & LINK_START_PURGE)
		lay_msg("%s", str(S_CART_PURGE));
}

static void cmd_result(void)
{
	static uint32_t seen;

	cmd_last_src(CMD_SRC_DEVICE, &done);
	if (done.ticket == seen)
		return;
	seen = done.ticket;
	switch (done.type) {
	case CMD_LED:
		break;
	case CMD_START:
		start_result(&done);
		break;
	case CMD_CART_READ:
	case CMD_CART_REWIND:
		if (done.res == CMD_ERR_CART)
			lay_msg("%s", cart_res_str(done.cart_res));
		else if (done.res != CMD_OK)
			refused(&done);
		else if (done.type == CMD_CART_REWIND)
			lay_msg("%s", str(S_CART_RESET));
		break;
	case CMD_AUTH_RESET:
		if (done.res == CMD_OK)
			lay_msg("%s", str(S_PASSWORD_RESET_DONE));
		else
			refused(&done);
		break;
	case CMD_FW_SWITCH:
		if (done.res == CMD_OK)
			lay_msg("%s", str(S_FIRMWARE_RESTARTING));
		else if (done.res == CMD_ERR_UPDATE)
			lay_msg(str(S_UPDATE_REFUSED), update_err_str(done.upd_err));
		else
			refused(&done);
		break;
	case CMD_STM32_UPDATE:
		if (done.res == CMD_ERR_UPDATE)
			lay_msg(str(S_UPDATE_REFUSED), stm32_update_err_str(done.upd_err));
		else if (done.res != CMD_OK)
			refused(&done);
		break;
	default:
		if (done.res != CMD_OK)
			refused(&done);
	}
}

static void key(const struct screen *scr, uint8_t k, const struct app_state *s)
{
	if (k == KEY_BACK) {
		if (!scr->active)
			nav_pop();
	} else if (k != KEY_TOUCH) {
		scr->key(k, s);
	} else if (scr->door_release) {
		ui_cmd_type(CMD_DOOR_RELEASE);
	}
}

// ---- standby ----

static void standby_enter(void)
{
	standby = SB_FADING;
	fade_end_us = esp_timer_get_time() + LIGHTS_FADE_OUT_MS * 1000LL;
	lights_fade_out();
}

static void standby_dark(void)
{
	lights_dark();
	display_sleep();
	standby = SB_DARK;
}

static void standby_exit(void)
{
	if (standby == SB_AWAKE)
		return;
	// The backlight stays at 0 until the frame is in panel RAM, so the panel wake is not visible
	if (standby == SB_DARK)
		display_wake();
	standby = SB_AWAKE;
	lights_fade_in();
}

static void standby_update(const struct screen *scr, const struct app_state *s, bool input)
{
	static uint8_t inputs_were;
	static uint32_t losses;
	static int64_t active_us;
	int64_t now = esp_timer_get_time();
	uint8_t inputs = s->link.status_valid ? s->link.st.inputs & (LINK_IN_DOOR_OPEN | LINK_IN_TANK_FULL) : inputs_were;
	// STM32 resets are not a wake source: the panel is re-initialised in the background (panel_reinit)
	bool event = inputs != inputs_were || s->link.stats.losses != losses;
	int64_t timeout_us = settings_get(SET_STANDBY_S) * 1000000LL;
	bool req = standby_req;

	inputs_were = inputs;
	losses = s->link.stats.losses;
	if (input || event || wake_req || !active_us || !scr->standby) {
		wake_req = false;
		active_us = now;
		standby_exit();
	}
	if (req)
		standby_req = false;
	if (standby == SB_AWAKE && scr->standby && (req || (timeout_us && now - active_us >= timeout_us)))
		standby_enter();
	if (standby == SB_FADING && now >= fade_end_us)
		standby_dark();
}

static void tick(lv_timer_t *t)
{
	static bool wdt_added;
	const struct screen *scr;
	uint8_t k;
	bool dark = standby != SB_AWAKE;
	bool input = false;

	if (!wdt_added)
		wdt_added = esp_task_wdt_add(NULL) == ESP_OK;
	esp_task_wdt_reset();
	app_get(&st);
	track(&st);
	cmd_result();
	if (input_count() != inputs_seen) {
		inputs_seen = input_count();
		input = true;
	}
	while (input_key(&k)) {
		input = true;
		// in standby a button only wakes, the touch key also acts
		if (dark && k != KEY_TOUCH)
			continue;
		if (pattern_req) {
			pattern_req = false;
			continue;
		}
		scr = current(&st);
		if ((k & KEY_REMOTE) && (k & ~KEY_REMOTE) == KEY_OK && scr->local_ok) {
			lay_msg("%s", str(S_CONFIRM_LOCAL));
			continue;
		}
		remote_key = k & KEY_REMOTE;
		key(scr, k & ~KEY_REMOTE, &st);
		remote_key = false;
	}
	scr = current(&st);
	lay_begin(&st);
	scr->render(&st);
	lay_end();
	lay_pattern(pattern_req);
	standby_update(scr, &st, input || pattern_req);
	lights_interior_update(&st, st.link.up && ui_cmd_pending() == CMD_COUNT);
	standby_allowed = scr->standby;
	alive = true;
}

bool ui_key_remote(void)
{
	return remote_key;
}

bool ui_sound(const char *text)
{
	return alive && sound_preview(text);
}

void ui_start(void)
{
	lights_init();
	sound_init();
	input_init();
	display_init(TICK_MS);

	lvgl_port_lock(0);
	lay_build();
	lv_timer_create(tick, TICK_MS, NULL);
	lvgl_port_unlock();

	input_start();
	lights_on();
	sound_key_click();
}

bool ui_running(void)
{
	return alive;
}

void ui_status(char *buf, size_t len)
{
	char in[160];
	lv_mem_monitor_t mon = { 0 };
	uint32_t last, max, count;

	input_status(in, sizeof(in));
	if (lvgl_port_lock(100)) {
		lv_mem_monitor(&mon);
		lvgl_port_unlock();
	}
	display_refr_stats(&last, &max, &count);
	snprintf(buf, len, "ui alive=%d standby=%s lv_mem=%u free=%u max_used=%u refr_us=%lu max=%lu count=%lu %s\n",
		 alive, ui_standby_state(), (unsigned)mon.total_size, (unsigned)mon.free_size, (unsigned)mon.max_used,
		 (unsigned long)last, (unsigned long)max, (unsigned long)count, in);
}

bool ui_standby(void)
{
	if (!alive || !standby_allowed)
		return false;
	standby_req = true;
	return true;
}

bool ui_pattern(bool on)
{
	if (!alive)
		return false;
	pattern_req = on;
	return true;
}

bool ui_wake(void)
{
	if (!alive)
		return false;
	wake_req = true;
	return true;
}

const char *ui_standby_state(void)
{
	static const char *const names[] = { [SB_AWAKE] = "off", [SB_FADING] = "fading", [SB_DARK] = "on" };

	return names[standby];
}
