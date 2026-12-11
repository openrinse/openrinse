// Start held by do not disturb: planned start, start now or cancel
#include "esp_timer.h"

#include "input.h"
#include "layout.h"
#include "screen.h"

#define OK_GUARD_US	1000000		// extra debounce to prevent accidental skip

static uint8_t sel;		// 0: start now, 1: cancel
static int64_t entered_us;

static bool active(const struct app_state *s)
{
	return s->wait.active && s->link.st.state == LINK_ST_IDLE;
}

static void enter(void)
{
	sel = 0;
	entered_us = esp_timer_get_time();
}

static void key(uint8_t key, const struct app_state *s)
{
	int o;

	if (key == KEY_OK && esp_timer_get_time() - entered_us < OK_GUARD_US)
		return;
	o = option_key(&sel, key);
	if (o >= 0)
		ui_cmd_type(o ? CMD_CANCEL : CMD_START_NOW);
}

static void render(const struct app_state *s)
{
	const struct cmd_wait *w = &s->wait;
	char t[8];

	lay_icon(ICON_CLOCK);
	lay_text(SL_OVER, "%s", cycle_title(&w->sel));
	if (w->start && fmt_clock(t, sizeof(t), w->start)) {
		lay_meta(NULL, "%s", str(S_SET_DND));
		lay_text(SL_TITLE, str(S_WAIT_START), t);
	} else {
		lay_str(SL_TITLE, S_STARTING);
	}
	if (s->link.st.inputs & LINK_IN_DOOR_OPEN)
		lay_str(SL_BODY, S_WAIT_DOOR);
	else if (!(s->link.st.inputs & LINK_IN_TANK_FULL))
		lay_str(SL_BODY, S_WAIT_TANK);
	else
		cycle_chips(&w->sel, w->start);
	lay_options(sel, S_ACT_START_NOW, S_ACT_CANCEL);
}

const struct screen scr_wait = {
	.enter = enter,
	.key = key,
	.render = render,
	.active = active,
	.standby = true,
	.door_release = true,
};
