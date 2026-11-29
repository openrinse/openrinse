// Cycle running: phase, cycle, remaining time, temperature, finish time, progress
#include "input.h"
#include "layout.h"
#include "screen.h"

static uint16_t total_s;

static enum str_id phase_name(uint8_t type)
{
	static const enum str_id names[LINK_PH_COUNT] = {
		[LINK_PH_EMPTY]		= S_PH_DRAIN,
		[LINK_PH_DRAIN]		= S_PH_DRAIN,
		[LINK_PH_FILL]		= S_PH_FILL,
		[LINK_PH_BATH]		= S_PH_WASH,
		[LINK_PH_BATH_PULSED]	= S_PH_RINSE,
		[LINK_PH_DRY]		= S_PH_DRY,
		[LINK_PH_WAIT]		= S_PH_WAIT,
		[LINK_PH_DOOR_DRY]	= S_PH_DRY,
	};

	return type < LINK_PH_COUNT ? names[type] : S_PH_UNKNOWN;
}

static void track(const struct app_state *s)
{
	const struct link_status *st = &s->link.st;

	if (!s->link.status_valid)
		return;
	if (st->state == LINK_ST_IDLE)
		total_s = 0;
	else if (st->remaining_s > total_s)
		total_s = st->remaining_s;
}

static bool active(const struct app_state *s)
{
	return s->link.st.state != LINK_ST_IDLE;
}

static void key(uint8_t key, const struct app_state *s)
{
	if (key == KEY_OK && s->link.st.state != LINK_ST_CANCELLING)
		ui_cmd_type(CMD_PAUSE);
}

static void render(const struct app_state *s)
{
	const struct link_status *st = &s->link.st;
	const char *no_dose = st->flags & LINK_FL_NO_DOSE ? str(S_RUN_NO_DOSING) : "";
	char t1[24], t2[24];

	if (st->state == LINK_ST_PREFILL)
		lay_str(LINE_MAIN, S_PREFILL);
	else if (st->state == LINK_ST_CANCELLING)
		lay_str(LINE_MAIN, S_CANCELLING);
	else
		lay_str(LINE_MAIN, phase_name(st->phase_type));
	fmt_time(t1, sizeof(t1), st->remaining_s);
	lay_text(LINE_SUB, str(S_RUN_LEFT), cycle_recipe_name(st->recipe), t1);
	fmt_temp(t2, sizeof(t2), st->temp_dc);
	if (st->setpoint_c)
		lay_text(LINE_DETAIL, str(S_RUN_WATER_SETPOINT), t2, st->setpoint_c, no_dose);
	else
		lay_text(LINE_DETAIL, str(S_RUN_WATER), t2, no_dose);
	if (st->state != LINK_ST_CANCELLING && fmt_ready(t1, sizeof(t1), st->remaining_s))
		lay_text(LINE_EXTRA, "%s", t1);
	if (total_s)
		lay_bar(100 * (total_s - st->remaining_s) / total_s);
	if (st->state != LINK_ST_CANCELLING)
		lay_str(LINE_HINT, S_HINT_PAUSE);
}

const struct screen scr_running = {
	.key = key,
	.render = render,
	.active = active,
	.track = track,
};
