// Main menu
#include "input.h"
#include "layout.h"
#include "screen.h"
#include "settings.h"

enum item { IDLE_START, IDLE_CHOOSE, IDLE_CASSETTE, IDLE_SETTINGS, IDLE_ITEMS };

static const enum str_id names[IDLE_ITEMS] = {
	[IDLE_START]	= S_START,
	[IDLE_CHOOSE]	= S_CHOOSE_CYCLE,
	[IDLE_CASSETTE]	= S_CASSETTE,
	[IDLE_SETTINGS]	= S_SETTINGS,
};

static uint8_t sel;

static void enter(void)
{
	sel = IDLE_START;
}

static void key(uint8_t key, const struct app_state *s)
{
	struct cycle_sel recent;

	if (key != KEY_OK) {
		sel = step_sel(sel, key, IDLE_ITEMS);
	} else if (sel == IDLE_SETTINGS) {
		nav_push(&scr_settings);
	} else if (sel == IDLE_CASSETTE) {
		nav_push(&scr_cassette);
	} else if (sel == IDLE_CHOOSE) {
		nav_push(&scr_cycles);
	} else {
		settings_recent_cycle(&recent);
		start_cycle(&recent, s);
	}
}

static void render(const struct app_state *s)
{
	struct cycle_sel cs;
	char line[48];

	if (sel == IDLE_START) {
		settings_recent_cycle(&cs);
		lay_text(LINE_MAIN, str(S_IDLE_START), cycle_title(&cs));
		cycle_summary(line, sizeof(line), &cs);
		lay_text(LINE_SUB, "%s", line);
		if (fmt_ready(line, sizeof(line), cycle_duration_s(&cs)))
			lay_text(LINE_DETAIL, "%s", line);
	} else {
		lay_str(LINE_MAIN, names[sel]);
	}
	if (s->link.st.inputs & LINK_IN_DOOR_OPEN)
		lay_str(LINE_EXTRA, S_DOOR_OPEN);
	else if (s->portal)
		lay_text(LINE_EXTRA, str(S_IDLE_WIFI_SETUP), s->host);
	lay_str(LINE_HINT, sel == IDLE_START ? S_HINT_IDLE_START : S_HINT_IDLE_OPEN);
}

const struct screen scr_idle = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
