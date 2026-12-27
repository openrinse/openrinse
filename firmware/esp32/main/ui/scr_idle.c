// Main menu: available update, settings, cassette or reservoir, then the visible cycles. Opens on the most recent
// cycle; OK starts it (custom opens the custom screen). Cassette or reservoir: OK asks for the rewind or reset.
#include <string.h>

#include "input.h"
#include "layout.h"
#include "screen.h"
#include "settings.h"
#include "ui.h"
#include "wallclock.h"

enum { ITEM_UPDATE = CYC_COUNT, ITEM_SETTINGS, ITEM_CASSETTE, ITEMS_MAX };

static uint8_t cur;		// item shown: cycle id or ITEM_*

static uint8_t items(uint8_t *list, const struct app_state *s)
{
	uint8_t n = 0;

	if (s->update.available)
		list[n++] = ITEM_UPDATE;
	list[n++] = ITEM_SETTINGS;
	if (!settings_get(SET_IGNORE_CASSETTE))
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
	for (uint8_t i = 0; i < n; i++)
		if (list[i] < CYC_COUNT)
			return i;
	return 0;
}

// The key press on the device replaces the confirmation
static void install(void)
{
	int err = update_install(!ui_key_remote());

	if (err)
		lay_msg(str(S_UPDATE_REFUSED), update_err_str(err));
}

static void rewind_ask(const struct app_state *s)
{
	if (s->reservoir || (s->cart_valid && s->cart.present && s->cart.full))
		nav_push(&scr_cassette);
	else if (!s->cart_valid || !s->cart.present)
		lay_msg("%s", str(S_CART_NONE));
	else
		lay_msg("%s", str(S_CART_UNKNOWN_TYPE));
}

static void enter(void)
{
	struct cycle_sel recent;

	settings_recent_cycle(&recent);
	cur = recent.id;
}

static void key(uint8_t key, const struct app_state *s)
{
	uint8_t list[ITEMS_MAX], n = items(list, s), i = position(list, n);
	struct cycle_sel cs;

	if (key == KEY_PREV || key == KEY_NEXT) {
		cur = list[(i + (key == KEY_NEXT ? 1 : n - 1)) % n];
		return;
	}
	if (key != KEY_OK)
		return;
	cur = list[i];
	if (cur == ITEM_UPDATE) {
		install();
	} else if (cur == ITEM_SETTINGS) {
		nav_push(&scr_settings);
	} else if (cur == ITEM_CASSETTE) {
		rewind_ask(s);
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
	cycle_chips(&cs, wallclock_dnd_end());
	lay_ok(id == CYC_CUSTOM ? S_ACT_OPEN : S_ACT_START);
}

static void render(const struct app_state *s)
{
	uint8_t list[ITEMS_MAX], n = items(list, s), i = position(list, n);

	cur = list[i];
	lay_hero();
	if (cur == ITEM_UPDATE) {
		lay_role(ROLE_WARN);
		lay_icon(ICON_DOWNLOAD);
		lay_str(SL_TITLE, S_UPDATE_AVAILABLE);
		if (strcmp(s->update.version, update_version()))
			lay_text(SL_BODY, str(S_UPDATE_VERSION), update_version(), s->update.version);
		else
			lay_text(SL_BODY, str(S_UPDATE_BUILD), s->update.version, s->update.build);
		lay_ok(S_ACT_INSTALL);
	} else if (cur == ITEM_SETTINGS) {
		lay_icon(ICON_SETTINGS);
		lay_str(SL_TITLE, S_SETTINGS);
		lay_ok(S_ACT_OPEN);
	} else if (cur == ITEM_CASSETTE) {
		lay_icon(ICON_DROP);
		lay_str(SL_TITLE, s->reservoir ? S_RESERVOIR : S_CASSETTE);
		cart_summary(SL_BODY, s);
		lay_ok(s->reservoir ? S_ACT_RESET : S_ACT_REWIND);
	} else {
		render_cycle(cur);
	}
	if (s->link.st.inputs & LINK_IN_DOOR_OPEN)
		lay_meta(NULL, "%s", str(S_DOOR_OPEN));
	else if (s->portal)
		lay_meta(ICON_WIFI, "%s", str(S_WIFI_SETUP));
	lay_list_wrap(i, n);
	if (list[0] == ITEM_UPDATE)
		lay_list_mark(0);
}

const struct screen scr_idle = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
