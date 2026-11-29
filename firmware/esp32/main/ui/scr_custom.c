// Custom cycle: time and temperature presets, start, back
#include "input.h"
#include "layout.h"
#include "screen.h"
#include "settings.h"

enum item { CUS_TIME, CUS_TEMP, CUS_START, CUS_BACK, CUS_ITEMS };

static uint8_t sel;
static struct cycle_sel custom;

static void enter(void)
{
	settings_recent_cycle(&custom);
	custom.id = CYC_CUSTOM;
	sel = CUS_TIME;
}

static void key(uint8_t key, const struct app_state *s)
{
	if (key != KEY_OK)
		sel = step_sel(sel, key, CUS_ITEMS);
	else if (sel == CUS_TIME)
		custom.minutes = custom_next_minutes(custom.minutes);
	else if (sel == CUS_TEMP)
		custom.temp_c = custom_next_temp(custom.temp_c);
	else if (sel == CUS_START)
		start_cycle(&custom, s);
	else
		nav_pop();
}

static void render(const struct app_state *s)
{
	static const enum str_id hints[CUS_ITEMS] = {
		[CUS_TIME]	= S_HINT_SELECT_CHANGE,
		[CUS_TEMP]	= S_HINT_SELECT_CHANGE,
		[CUS_START]	= S_HINT_SELECT_START,
		[CUS_BACK]	= S_HINT_SELECT_BACK,
	};
	char line[48];

	lay_str(LINE_MAIN, S_CUSTOM);
	if (sel == CUS_TIME)
		lay_text(LINE_SUB, str(S_CUSTOM_TIME), custom.minutes);
	else if (sel == CUS_TEMP)
		lay_text(LINE_SUB, str(S_CUSTOM_TEMP), custom.temp_c);
	else
		lay_str(LINE_SUB, sel == CUS_START ? S_START : S_BACK);
	cycle_summary(line, sizeof(line), &custom);
	lay_text(LINE_DETAIL, "%s", line);
	if (fmt_ready(line, sizeof(line), cycle_duration_s(&custom)))
		lay_text(LINE_EXTRA, "%s", line);
	lay_str(LINE_HINT, hints[sel]);
}

const struct screen scr_custom = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
