// Choose cycle: visible cycles, then back
#include "input.h"
#include "layout.h"
#include "screen.h"
#include "settings.h"

static uint8_t sel;

static void enter(void)
{
	struct cycle_sel recent;

	settings_recent_cycle(&recent);
	sel = recent.id;
}

static void key(uint8_t key, const struct app_state *s)
{
	struct cycle_sel cs = { .id = sel };

	if (key != KEY_OK)
		sel = step_visible(sel, key);
	else if (sel == LIST_BACK)
		nav_pop();
	else if (sel == CYC_CUSTOM)
		nav_push(&scr_custom);
	else
		start_cycle(&cs, s);
}

static void render(const struct app_state *s)
{
	struct cycle_sel cs = { .id = sel };
	char line[48];

	lay_str(LINE_MAIN, S_CHOOSE_CYCLE);
	if (sel == LIST_BACK) {
		lay_str(LINE_SUB, S_BACK);
		lay_str(LINE_HINT, S_HINT_SELECT_BACK);
		return;
	}
	lay_text(LINE_SUB, "%s", cycle_get(sel)->name);
	if (sel == CYC_CUSTOM) {
		lay_str(LINE_DETAIL, S_CUSTOM_CHOOSE);
		lay_str(LINE_HINT, S_HINT_SELECT_OPEN);
		return;
	}
	cycle_summary(line, sizeof(line), &cs);
	lay_text(LINE_DETAIL, "%s", line);
	if (fmt_ready(line, sizeof(line), cycle_duration_s(&cs)))
		lay_text(LINE_EXTRA, "%s", line);
	lay_str(LINE_HINT, S_HINT_SELECT_START);
}

const struct screen scr_cycles = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
