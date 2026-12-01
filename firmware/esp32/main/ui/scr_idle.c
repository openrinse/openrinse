// Main menu: settings, cassette, then the visible cycles. Opens on the most recent cycle; OK starts it (custom
// opens the custom screen).
#include "input.h"
#include "layout.h"
#include "screen.h"
#include "settings.h"

enum { ITEM_SETTINGS = CYC_COUNT, ITEM_CASSETTE, ITEMS_MAX };

static uint8_t cur;		// item shown: cycle id or ITEM_*

static uint8_t items(uint8_t *list)
{
	uint8_t n = 0;

	list[n++] = ITEM_SETTINGS;
	list[n++] = ITEM_CASSETTE;
	for (uint8_t c = 0; c < CYC_COUNT; c++)
		if (settings_cycle_visible(c))
			list[n++] = c;
	return n;
}

static uint8_t position(const uint8_t *list, uint8_t n)
{
	for (uint8_t i = 0; i < n; i++)
		if (list[i] == cur)
			return i;
	return 2;
}

static void enter(void)
{
	struct cycle_sel recent;

	settings_recent_cycle(&recent);
	cur = recent.id;
}

static void key(uint8_t key, const struct app_state *s)
{
	uint8_t list[ITEMS_MAX], n = items(list), i = position(list, n);
	struct cycle_sel cs;

	if (key == KEY_PREV || key == KEY_NEXT) {
		cur = list[(i + (key == KEY_NEXT ? 1 : n - 1)) % n];
		return;
	}
	if (key != KEY_OK)
		return;
	cur = list[i];
	if (cur == ITEM_SETTINGS) {
		nav_push(&scr_settings);
	} else if (cur == ITEM_CASSETTE) {
		nav_push(&scr_cassette);
	} else if (cur == CYC_CUSTOM) {
		nav_push(&scr_custom);
	} else {
		settings_recent_cycle(&cs);
		if (cs.id != cur)
			cs = (struct cycle_sel){ .id = cur };
		start_cycle(&cs, s);
	}
}

static void render_cycle(uint8_t id)
{
	struct cycle_sel recent, cs = { .id = id };

	settings_recent_cycle(&recent);
	if (recent.id == id)
		lay_str(SL_OVER, S_IDLE_RECENT);
	if (id == CYC_CUSTOM) {
		cs = recent;
		cs.id = id;
	}
	lay_text(SL_TITLE, "%s", cycle_get(id)->name);
	cycle_chips(&cs);
	lay_ok(id == CYC_CUSTOM ? S_ACT_OPEN : S_ACT_START);
}

static void render(const struct app_state *s)
{
	uint8_t list[ITEMS_MAX], n = items(list), i = position(list, n);

	cur = list[i];
	lay_hero();
	if (cur == ITEM_SETTINGS) {
		lay_icon(ICON_SETTINGS);
		lay_str(SL_TITLE, S_SETTINGS);
		lay_ok(S_ACT_OPEN);
	} else if (cur == ITEM_CASSETTE) {
		lay_icon(ICON_DROP);
		lay_str(SL_TITLE, S_CASSETTE);
		cart_summary(SL_BODY, s);
		lay_ok(S_ACT_OPEN);
	} else {
		render_cycle(cur);
	}
	if (s->link.st.inputs & LINK_IN_DOOR_OPEN)
		lay_meta(NULL, "%s", str(S_DOOR_OPEN));
	else if (s->portal)
		lay_meta(ICON_WIFI, "%s", str(S_WIFI_SETUP));
	lay_list_wrap(i, n);
}

const struct screen scr_idle = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
