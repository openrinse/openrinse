// Settings: generated from the settings schema (SETTING_DEVICE, schema order), then network and back. The hidden
// cycles mask opens the cycles screen, network the network screen.
#include <stdio.h>

#include "esp_netif_ip_addr.h"

#include "input.h"
#include "layout.h"
#include "screen.h"
#include "settings.h"
#include "wifi.h"

enum { ITEM_NETWORK = SET_COUNT, ITEM_PASSWORD, ITEM_BACK, ITEMS_MAX };

// Device texts per value instead of settings_format(), and per value details; S_NONE: none
struct device_text {
	enum str_id value[SETTING_ENUM_MAX];
	enum str_id detail[SETTING_ENUM_MAX];
};

static const struct device_text texts[SET_COUNT] = {
	[SET_FILL] = {
		.value = { [LINK_FILL_NV] = S_FILL_MANUAL, [LINK_FILL_YV] = S_FILL_SUPPLY },
		.detail = { [LINK_FILL_NV] = S_FILL_MANUAL_DETAIL, [LINK_FILL_YV] = S_FILL_SUPPLY_DETAIL },
	},
	[SET_DOSE_WITHOUT_CASSETTE] = {
		.detail = { S_DOSE_DETAIL, S_DOSE_DETAIL },
	},
};

static uint8_t items[ITEMS_MAX];
static uint8_t count, sel, cycle_sel;
static bool reset_confirm;

static bool editable(const struct setting_def *d)
{
	return d->type == SETTING_BOOL || d->type == SETTING_ENUM;
}

static void enter(void)
{
	count = 0;
	for (int id = 0; id < SET_COUNT; id++)
		if (settings_def(id)->access & SETTING_DEVICE)
			items[count++] = id;
	items[count++] = ITEM_NETWORK;
	items[count++] = ITEM_PASSWORD;
	items[count++] = ITEM_BACK;
	sel = 0;
	reset_confirm = false;
}

static void change(enum setting_id id)
{
	const struct setting_def *d = settings_def(id);
	uint32_t v = settings_get(id);

	if (settings_set(id, v >= d->max ? d->min : v + 1, SETTING_SRC_DEVICE))
		lay_msg("%s", str(S_SETTING_NOT_STORED));
}

static void password_key(uint8_t key, const struct app_state *s)
{
	if (reset_confirm) {
		reset_confirm = false;
		if (key == KEY_OK)
			ui_cmd_type(CMD_AUTH_RESET);
	} else if (s->password_set) {
		reset_confirm = true;
	} else {
		lay_msg("%s", str(S_NO_PASSWORD));
	}
}

static void key(uint8_t key, const struct app_state *s)
{
	uint8_t item = items[sel];

	if (item == ITEM_PASSWORD && (key == KEY_OK || reset_confirm))
		password_key(key, s);
	else if (key != KEY_OK)
		sel = step_sel(sel, key, count);
	else if (item == ITEM_BACK)
		nav_pop();
	else if (item == SET_HIDDEN_CYCLES)
		nav_push(&scr_visible);
	else if (item == ITEM_NETWORK)
		nav_push(&scr_network);
	else if (item < SET_COUNT && editable(settings_def(item)))
		change(item);
}

static void render_setting(enum setting_id id)
{
	const struct setting_def *d = settings_def(id);
	const struct device_text *t = &texts[id];
	uint32_t v = settings_get(id);
	bool per_value = editable(d) && v < SETTING_ENUM_MAX;
	char value[SETTING_STR_MAX + 1];

	if (per_value && t->value[v])
		snprintf(value, sizeof(value), "%s", str(t->value[v]));
	else
		settings_format(id, value, sizeof(value));
	lay_text(LINE_SUB, str(S_LABEL_VALUE), str(d->label), value);
	if (per_value && t->detail[v])
		lay_str(LINE_DETAIL, t->detail[v]);
	lay_str(LINE_HINT, editable(d) ? S_HINT_SELECT_CHANGE : S_HINT_SELECT);
}

static enum str_id wifi_state_str(const struct app_state *s)
{
	switch (s->wifi_state) {
	case WIFI_CONNECTED:
		return S_CONNECTED;
	case WIFI_CONNECTING:
		return S_NOT_CONNECTED;
	default:
		return S_NOT_SET_UP;
	}
}

static void render_host_ip(enum line l, const struct app_state *s)
{
	esp_ip4_addr_t a = { .addr = s->ip };
	char ip[16] = "-";

	if (s->ip)
		snprintf(ip, sizeof(ip), IPSTR, IP2STR(&a));
	lay_text(l, str(S_NETWORK_DETAIL), s->host, ip);
}

static void render_network(const struct app_state *s)
{
	lay_text(LINE_SUB, str(S_LABEL_VALUE), str(S_NETWORK), str(s->portal ? S_SETUP_MODE : wifi_state_str(s)));
	render_host_ip(LINE_DETAIL, s);
	lay_str(LINE_HINT, S_HINT_SELECT_OPEN);
}

static void render_password(const struct app_state *s)
{
	lay_str(LINE_SUB, S_PASSWORD_RESET_ITEM);
	if (reset_confirm) {
		lay_str(LINE_DETAIL, S_PASSWORD_RESET_CONFIRM);
		lay_str(LINE_HINT, S_HINT_CANCEL_CONFIRM);
	} else {
		lay_str(LINE_DETAIL, s->password_set ? S_PASSWORD_SET : S_NO_PASSWORD);
		lay_str(LINE_HINT, S_HINT_SELECT_CONFIRM);
	}
}

static void render(const struct app_state *s)
{
	uint8_t item = items[sel];

	lay_str(LINE_MAIN, S_SETTINGS);
	if (item == ITEM_BACK) {
		lay_str(LINE_SUB, S_BACK);
		lay_str(LINE_HINT, S_HINT_SELECT_BACK);
	} else if (item == ITEM_NETWORK) {
		render_network(s);
	} else if (item == ITEM_PASSWORD) {
		render_password(s);
	} else if (item == SET_HIDDEN_CYCLES) {
		lay_str(LINE_SUB, settings_def(item)->label);
		lay_text(LINE_DETAIL, str(S_CYCLES_SHOWN), visible_count(), (unsigned)CYC_COUNT);
		lay_str(LINE_HINT, S_HINT_SELECT_OPEN);
	} else {
		render_setting(item);
	}
}

const struct screen scr_settings = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};

// ---- cycles: shown or hidden in choose cycle ----

static void cycles_enter(void)
{
	cycle_sel = 0;
}

static void cycles_key(uint8_t key, const struct app_state *s)
{
	uint32_t hidden = settings_get(SET_HIDDEN_CYCLES);

	if (key != KEY_OK)
		cycle_sel = step_sel(cycle_sel, key, LIST_BACK + 1);
	else if (cycle_sel == LIST_BACK)
		nav_pop();
	else if (settings_cycle_visible(cycle_sel) && visible_count() == 1)
		lay_msg("%s", str(S_ONE_CYCLE_VISIBLE));
	else if (settings_set(SET_HIDDEN_CYCLES, hidden ^ 1u << cycle_sel, SETTING_SRC_DEVICE))
		lay_msg("%s", str(S_SETTING_NOT_STORED));
}

static void cycles_render(const struct app_state *s)
{
	lay_str(LINE_MAIN, settings_def(SET_HIDDEN_CYCLES)->label);
	if (cycle_sel == LIST_BACK) {
		lay_str(LINE_SUB, S_BACK);
		lay_str(LINE_HINT, S_HINT_SELECT_BACK);
		return;
	}
	lay_text(LINE_SUB, str(S_LABEL_VALUE), cycle_get(cycle_sel)->name,
		 str(settings_cycle_visible(cycle_sel) ? S_CYCLE_SHOWN : S_CYCLE_HIDDEN));
	lay_str(LINE_HINT, S_HINT_SELECT_CHANGE);
}

const struct screen scr_visible = {
	.enter = cycles_enter,
	.key = cycles_key,
	.render = cycles_render,
	.standby = true,
	.door_release = true,
};

// ---- network: state, Wi-Fi setup with confirmation ----

enum net_item { NET_STATE, NET_SETUP, NET_BACK, NET_ITEMS };

static uint8_t net_sel;
static bool net_confirm;

static void net_enter(void)
{
	net_sel = NET_STATE;
	net_confirm = false;
}

static void net_key(uint8_t key, const struct app_state *s)
{
	if (net_confirm) {
		net_confirm = false;
		if (key == KEY_OK)
			wifi_portal_request();
		return;
	}
	if (key != KEY_OK)
		net_sel = step_sel(net_sel, key, NET_ITEMS);
	else if (net_sel == NET_BACK)
		nav_pop();
	else if (net_sel == NET_SETUP && s->portal)
		lay_msg("%s", str(S_WIFI_SETUP_ACTIVE));
	else if (net_sel == NET_SETUP)
		net_confirm = true;
}

static void net_render_state(const struct app_state *s)
{
	lay_text(LINE_SUB, str(S_LABEL_VALUE), str(S_WIFI), str(wifi_state_str(s)));
	if (s->portal) {
		lay_text(LINE_DETAIL, str(S_WIFI_SETUP_JOIN), s->host);
		lay_text(LINE_EXTRA, str(S_WIFI_SETUP_OPEN), WIFI_SETUP_URL);
	} else {
		render_host_ip(LINE_DETAIL, s);
		lay_str(LINE_EXTRA, s->password_set ? S_PASSWORD_SET : S_NO_PASSWORD);
	}
	lay_str(LINE_HINT, S_HINT_SELECT);
}

static void net_render_setup(const struct app_state *s)
{
	lay_str(LINE_SUB, S_WIFI_SETUP);
	if (net_confirm) {
		lay_str(LINE_DETAIL, S_WIFI_SETUP_CONFIRM);
		lay_str(LINE_HINT, S_HINT_CANCEL_CONFIRM);
	} else if (s->portal) {
		lay_str(LINE_DETAIL, S_WIFI_SETUP_ACTIVE);
		lay_text(LINE_EXTRA, str(S_WIFI_SETUP_OPEN), WIFI_SETUP_URL);
		lay_str(LINE_HINT, S_HINT_SELECT);
	} else {
		lay_text(LINE_DETAIL, str(S_WIFI_SETUP_START), s->host);
		lay_str(LINE_HINT, S_HINT_SELECT_START);
	}
}

static void net_render(const struct app_state *s)
{
	lay_str(LINE_MAIN, S_NETWORK);
	if (net_sel == NET_STATE) {
		net_render_state(s);
	} else if (net_sel == NET_SETUP) {
		net_render_setup(s);
	} else {
		lay_str(LINE_SUB, S_BACK);
		lay_str(LINE_HINT, S_HINT_SELECT_BACK);
	}
}

const struct screen scr_network = {
	.enter = net_enter,
	.key = net_key,
	.render = net_render,
	.standby = true,
	.door_release = true,
};
