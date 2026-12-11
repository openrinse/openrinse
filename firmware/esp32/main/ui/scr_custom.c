// Custom cycle: time and temperature presets, start
#include "input.h"
#include "layout.h"
#include "screen.h"
#include "settings.h"
#include "wallclock.h"

enum item { CUS_TIME, CUS_TEMP, CUS_START, CUS_ITEMS };

static uint8_t sel;
static struct cycle_sel custom;

static void enter(void)
{
	settings_recent_cycle(&custom);
	custom.id = CYC_CUSTOM;
	if (!custom.minutes)
		custom.minutes = custom_next_minutes(0);
	if (!custom.temp_c)
		custom.temp_c = custom_next_temp(0);
	sel = CUS_TIME;
}

static void key(uint8_t key, const struct app_state *s)
{
	if (list_step(&sel, key, CUS_ITEMS) || key != KEY_OK)
		return;
	if (sel == CUS_TIME)
		custom.minutes = custom_next_minutes(custom.minutes);
	else if (sel == CUS_TEMP)
		custom.temp_c = custom_next_temp(custom.temp_c);
	else
		start_cycle(&custom, s);
}

static void render(const struct app_state *s)
{
	lay_str(SL_OVER, S_CUSTOM);
	if (sel == CUS_TIME)
		lay_text(SL_TITLE, str(S_CUSTOM_TIME), custom.minutes);
	else if (sel == CUS_TEMP)
		lay_text(SL_TITLE, str(S_CUSTOM_TEMP), custom.temp_c);
	else
		lay_str(SL_TITLE, S_START);
	cycle_chips(&custom, wallclock_dnd_end());
	lay_list(sel, CUS_ITEMS, true);
	lay_ok(sel == CUS_START ? S_ACT_START : S_ACT_CHANGE);
}

const struct screen scr_custom = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
