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
		sound_melody(MELODY_ATTENTION);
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
	int o = option_key(&sel, key);

	if (o >= 0)
		ui_cmd_type(o || water(s) ? CMD_CANCEL : CMD_RESUME);
}

static void render(const struct app_state *s)
{
	bool user = s->link.st.pause_reason == LINK_PAUSE_USER;

	lay_role(user ? ROLE_NORMAL : ROLE_WARN);
	if (water(s)) {
		lay_icon(ICON_WARN);
		lay_str(SL_TITLE, reason(s->link.st.pause_reason));
		lay_str(SL_BODY, S_FILL_TANK);
		lay_ok(S_ACT_CANCEL);
		return;
	}
	run_frame(s);
	lay_str(SL_TITLE, reason(s->link.st.pause_reason));
	lay_options(sel, S_ACT_RESUME, S_ACT_CANCEL_CYCLE);
}

const struct screen scr_paused = {
	.key = key,
	.render = render,
	.active = active,
	.track = track,
	.door_release = true,
};
