// Cycle paused: reason, resume or cancel. Water pause (before the first phase): cancel only, continues when full
#include "input.h"
#include "layout.h"
#include "screen.h"
#include "sound.h"

static uint8_t sel;		// 0: resume, 1: cancel

static enum str_id reason(uint8_t r)
{
	switch (r) {
	case LINK_PAUSE_DOOR:
		return S_DOOR_OPEN;
	case LINK_PAUSE_WATER:
		return S_PAUSE_WATER;
	}
	return S_PAUSED;
}

static void track(const struct app_state *s)
{
	static bool water_seen;
	bool w;

	if (!s->link.status_valid)
		return;
	w = s->link.st.state == LINK_ST_PAUSED && s->link.st.pause_reason == LINK_PAUSE_WATER;
	if (w && !water_seen)
		sound_alert();
	water_seen = w;
	if (s->link.st.state != LINK_ST_PAUSED)
		sel = 0;
}

static bool active(const struct app_state *s)
{
	return s->link.st.state == LINK_ST_PAUSED;
}

static bool water(const struct app_state *s)
{
	return s->link.st.pause_reason == LINK_PAUSE_WATER;
}

static void key(uint8_t key, const struct app_state *s)
{
	if (water(s)) {
		if (key == KEY_OK)
			ui_cmd_type(CMD_CANCEL);
	} else if (key != KEY_OK)
		sel ^= 1;
	else
		ui_cmd_type(sel ? CMD_CANCEL : CMD_RESUME);
}

static void render(const struct app_state *s)
{
	char t[24];

	lay_colour(COL_WARN);
	lay_str(LINE_MAIN, reason(s->link.st.pause_reason));
	fmt_time(t, sizeof(t), s->link.st.remaining_s);
	lay_text(LINE_SUB, str(S_REMAINING), t);
	if (water(s)) {
		lay_str(LINE_DETAIL, S_FILL_TANK);
		lay_str(LINE_HINT, S_HINT_CANCEL);
		return;
	}
	lay_str(LINE_DETAIL, sel ? S_SEL_CANCEL : S_SEL_RESUME);
	lay_str(LINE_HINT, S_HINT_SELECT_CONFIRM);
}

const struct screen scr_paused = {
	.key = key,
	.render = render,
	.active = active,
	.track = track,
	.door_release = true,
};
