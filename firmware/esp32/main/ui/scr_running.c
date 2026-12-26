// Cycle running: cycle, phase, remaining time, temperature, finish time, progress
#include "input.h"
#include "layout.h"
#include "screen.h"
#include "sound.h"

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
		[LINK_PH_UV]		= S_PH_UV,
	};

	return type < LINK_PH_COUNT ? names[type] : S_PH_UNKNOWN;
}

static void track(const struct app_state *s)
{
	const struct link_status *st = &s->link.st;
	static uint32_t starts;
	static bool start_sound;
	static uint8_t state;

	start_sound |= s->link.starts != starts;
	starts = s->link.starts;
	if (!s->link.status_valid)
		return;
	// First STATUS of the new cycle; a start into the water pause gets the attention melody only, a tank fill none
	if (start_sound && st->state != LINK_ST_IDLE) {
		if (st->recipe != LINK_RCP_TANK && (st->state != LINK_ST_PAUSED || st->pause_reason != LINK_PAUSE_WATER))
			sound_melody(MELODY_START);
		start_sound = false;
	}
	if (st->state == LINK_ST_IDLE)
		total_s = 0;
	else if (st->remaining_s > total_s || (st->state == LINK_ST_CANCELLING && state != LINK_ST_CANCELLING))
		total_s = st->remaining_s;
	state = st->state;
}

static bool circulating(const struct link_status *st)
{
	return st->state == LINK_ST_RUNNING &&
	       (st->phase_type == LINK_PH_BATH || st->phase_type == LINK_PH_BATH_PULSED);
}

void run_frame(const struct app_state *s)
{
	const struct link_status *st = &s->link.st;
	// A UV phase has it in the title
	bool uv = (st->outputs & (1u << LINK_OUT_UV_LAMP)) && st->phase_type != LINK_PH_UV;
	char t[16];

	lay_text(SL_OVER, "%s", cycle_recipe_name(st->recipe));
	if (st->temp_dc != LINK_TEMP_INVALID)
		lay_meta(NULL, str(uv ? S_RUN_WATER_UV : S_RUN_WATER),
			 (st->temp_dc + (st->temp_dc < 0 ? -5 : 5)) / 10);
	fmt_time(t, sizeof(t), st->remaining_s);
	lay_big(t, "");
	if (st->state != LINK_ST_CANCELLING && fmt_ready(t, sizeof(t), st->remaining_s))
		lay_aside("%s", t);
	if (total_s)
		lay_progress((uint32_t)LAY_PROGRESS_MAX * (total_s - st->remaining_s) / total_s, circulating(st));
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

	run_frame(s);
	if (st->state == LINK_ST_PREFILL) {
		lay_str(SL_TITLE, st->flags & LINK_FL_START_DELAY ? S_STARTING : S_PREFILL);
	} else if (st->state == LINK_ST_CANCELLING) {
		lay_str(SL_TITLE, S_CANCELLING);
		return;
	} else {
		lay_str(SL_TITLE, phase_name(st->phase_type));
	}
	lay_ok(S_ACT_PAUSE);
}

const struct screen scr_running = {
	.key = key,
	.render = render,
	.active = active,
	.track = track,
};
