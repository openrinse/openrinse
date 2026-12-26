// Settings: generated from the settings schema (SETTING_DEVICE, schema order), then network and back. The hidden
// cycles mask opens the cycles screen, network the network screen.
#include <stdio.h>

#include "esp_netif_ip_addr.h"

#include "input.h"
#include "layout.h"
#include "screen.h"
#include "settings.h"
#include "ui.h"
#include "update.h"
#include "wifi.h"

enum { ITEM_NETWORK = SET_COUNT, ITEM_PASSWORD, ITEM_FIRMWARE, ITEMS_MAX };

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
	[SET_UV_WASH] = {
		.detail = { S_NONE, S_UV_WASH_DETAIL },
	},
	[SET_RESERVOIR] = {
		.detail = { S_NONE, S_DOSE_DETAIL },
	},
};

static uint8_t items[ITEMS_MAX];
static uint8_t count, sel, cycle_sel, option;
static bool reset_confirm, fw_confirm, fw_other_valid;
static char fw_other[32];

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
	items[count++] = ITEM_FIRMWARE;
	sel = 0;
	reset_confirm = false;
	fw_confirm = false;
	fw_other_valid = update_other_version(fw_other, sizeof(fw_other));
}

// Injected keys change settings as a network source: confirmation-gated settings stay on the device keys
static void set(enum setting_id id, uint32_t v)
{
	int err = settings_set(id, v, ui_key_remote() ? SETTING_SRC_NETWORK : SETTING_SRC_DEVICE);

	if (err == SETTINGS_ERR_ACCESS)
		lay_msg("%s", str(S_CONFIRM_LOCAL));
	else if (err)
		lay_msg("%s", str(S_SETTING_NOT_STORED));
}

static void change(enum setting_id id)
{
	const struct setting_def *d = settings_def(id);
	uint32_t v = settings_get(id);

	set(id, v >= d->max ? d->min : v + 1);
}

static void password_key(uint8_t key, const struct app_state *s)
{
	int o;

	if (reset_confirm) {
		o = option_key(&option, key);
		if (o >= 0)
			reset_confirm = false;
		if (o == 0)
			ui_cmd_type(CMD_AUTH_RESET);
	} else if (s->password_set) {
		reset_confirm = true;
		option = 0;
	} else {
		lay_msg("%s", str(S_NO_PASSWORD));
	}
}

// Injected keys must not boot an image that was written but not confirmed on the device
static void firmware_key(uint8_t key)
{
	int o;

	if (ui_key_remote()) {
		lay_msg("%s", str(S_CONFIRM_LOCAL));
	} else if (fw_confirm) {
		o = option_key(&option, key);
		if (o >= 0)
			fw_confirm = false;
		if (o == 0)
			ui_cmd_type(CMD_FW_SWITCH);
	} else if (fw_other_valid) {
		fw_confirm = true;
		option = 0;
	}
}

static void key(uint8_t key, const struct app_state *s)
{
	uint8_t item = items[sel];

	if (item == ITEM_PASSWORD && (key == KEY_OK || reset_confirm))
		password_key(key, s);
	else if (item == ITEM_FIRMWARE && (key == KEY_OK || fw_confirm))
		firmware_key(key);
	else if (list_step(&sel, key, count) || key != KEY_OK)
		return;
	else if (item == SET_HIDDEN_CYCLES)
		nav_push(&scr_visible);
	else if (item == ITEM_NETWORK)
		nav_push(&scr_network);
	else if (item < SET_COUNT && editable(settings_def(item)))
		change(item);
}

static const char *value_text(enum setting_id id, uint32_t v)
{
	const struct setting_def *d = settings_def(id);

	if (v < SETTING_ENUM_MAX && texts[id].value[v])
		return str(texts[id].value[v]);
	if (d->type == SETTING_BOOL)
		return str(v ? S_ON : S_OFF);
	if (v < SETTING_ENUM_MAX && d->labels[v])
		return str(d->labels[v]);
	return v < SETTING_ENUM_MAX && d->names[v] ? d->names[v] : "";
}

// Values as a button group (at most LAY_SEGS values), other settings as text
static void render_setting(enum setting_id id)
{
	const struct setting_def *d = settings_def(id);
	uint32_t v = settings_get(id);
	char value[SETTING_STR_MAX + 1];
	const char *labels[LAY_SEGS];
	unsigned n = 0;

	lay_str(SL_TITLE, d->label);
	if (editable(d) && d->max - d->min < LAY_SEGS) {
		for (uint32_t i = d->min; i <= d->max; i++)
			labels[n++] = value_text(id, i);
		lay_segments(v - d->min, n, labels);
		lay_ok(S_ACT_CHANGE);
	} else if (editable(d)) {
		lay_text(SL_BODY, "%s", value_text(id, v));
		lay_ok(S_ACT_CHANGE);
	} else {
		settings_format(id, value, sizeof(value));
		lay_text(SL_BODY, "%s", value);
	}
	if (v < SETTING_ENUM_MAX && texts[id].detail[v])
		lay_str(SL_DETAIL, texts[id].detail[v]);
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

static void render_host_ip(enum slot l, const struct app_state *s)
{
	esp_ip4_addr_t a = { .addr = s->ip };
	char ip[16] = "-";

	if (s->ip)
		snprintf(ip, sizeof(ip), IPSTR, IP2STR(&a));
	lay_text(l, str(S_NETWORK_DETAIL), s->host, ip);
}

static void render_network(const struct app_state *s)
{
	lay_str(SL_TITLE, S_NETWORK);
	lay_str(SL_BODY, s->portal ? S_SETUP_MODE : wifi_state_str(s));
	render_host_ip(SL_DETAIL, s);
	lay_ok(S_ACT_OPEN);
}

static void render_password(const struct app_state *s)
{
	lay_str(SL_TITLE, S_PASSWORD_RESET_ITEM);
	lay_str(SL_BODY, s->password_set ? S_PASSWORD_SET : S_NO_PASSWORD);
	if (reset_confirm) {
		lay_role(ROLE_WARN);
		lay_str(SL_DETAIL, S_PASSWORD_RESET_CONFIRM);
		lay_options(option, S_ACT_DELETE, S_ACT_CANCEL);
	} else if (s->password_set) {
		lay_ok(S_ACT_DELETE);
	}
}

static void render_firmware(void)
{
	lay_str(SL_TITLE, S_FIRMWARE);
	lay_text(SL_BODY, str(S_FIRMWARE_RUNNING), update_version());
	if (fw_confirm) {
		lay_role(ROLE_WARN);
		lay_text(SL_DETAIL, str(S_FIRMWARE_SWITCH_CONFIRM), fw_other);
		lay_options(option, S_ACT_SWITCH, S_ACT_CANCEL);
	} else if (fw_other_valid) {
		lay_text(SL_DETAIL, str(S_FIRMWARE_OTHER), fw_other);
		lay_ok(S_ACT_SWITCH);
	} else {
		lay_str(SL_DETAIL, S_FIRMWARE_NO_OTHER);
	}
}

static void render(const struct app_state *s)
{
	uint8_t item = items[sel];

	lay_str(SL_OVER, S_SETTINGS);
	lay_list(sel, count, true);
	if (item == ITEM_NETWORK) {
		render_network(s);
	} else if (item == ITEM_PASSWORD) {
		render_password(s);
	} else if (item == ITEM_FIRMWARE) {
		render_firmware();
	} else if (item == SET_HIDDEN_CYCLES) {
		lay_str(SL_TITLE, settings_def(item)->label);
		lay_text(SL_BODY, str(S_CYCLES_SHOWN), visible_count(), (unsigned)CYC_COUNT);
		lay_ok(S_ACT_OPEN);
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

// ---- cycles: shown or hidden in the main menu ----

static void cycles_enter(void)
{
	cycle_sel = 0;
}

static void cycles_key(uint8_t key, const struct app_state *s)
{
	uint32_t hidden = settings_get(SET_HIDDEN_CYCLES);

	if (list_step(&cycle_sel, key, CYC_COUNT) || key != KEY_OK)
		return;
	if (settings_cycle_visible(cycle_sel) && visible_count() == 1)
		lay_msg("%s", str(S_ONE_CYCLE_VISIBLE));
	else
		set(SET_HIDDEN_CYCLES, hidden ^ 1u << cycle_sel);
}

static void cycles_render(const struct app_state *s)
{
	lay_str(SL_OVER, settings_def(SET_HIDDEN_CYCLES)->label);
	lay_list(cycle_sel, CYC_COUNT, true);
	lay_text(SL_TITLE, "%s", cycle_get(cycle_sel)->name);
	lay_str(SL_BODY, settings_cycle_visible(cycle_sel) ? S_CYCLE_SHOWN : S_CYCLE_HIDDEN);
	lay_ok(S_ACT_CHANGE);
}

const struct screen scr_visible = {
	.enter = cycles_enter,
	.key = cycles_key,
	.render = cycles_render,
	.standby = true,
	.door_release = true,
};

// ---- network: state, Wi-Fi setup with confirmation ----

enum net_item { NET_STATE, NET_SETUP, NET_ITEMS };

static uint8_t net_sel;
static bool net_confirm;

static void net_enter(void)
{
	net_sel = NET_STATE;
	net_confirm = false;
}

static void net_key(uint8_t key, const struct app_state *s)
{
	int o;

	if (net_confirm) {
		o = option_key(&option, key);
		if (o >= 0)
			net_confirm = false;
		if (o == 0)
			wifi_portal_request();
		return;
	}
	if (list_step(&net_sel, key, NET_ITEMS) || key != KEY_OK || net_sel != NET_SETUP)
		return;
	if (s->portal) {
		lay_msg("%s", str(S_WIFI_SETUP_ACTIVE));
	} else {
		net_confirm = true;
		option = 0;
	}
}

static void net_render_state(const struct app_state *s)
{
	lay_str(SL_TITLE, S_WIFI);
	if (s->portal) {
		lay_text(SL_DETAIL, str(S_WIFI_SETUP_JOIN), s->host);
		lay_text(SL_BODY, str(S_WIFI_SETUP_OPEN), WIFI_SETUP_URL);
	} else {
		lay_str(SL_BODY, wifi_state_str(s));
		render_host_ip(SL_DETAIL, s);
	}
}

static void net_render_setup(const struct app_state *s)
{
	lay_str(SL_TITLE, S_WIFI_SETUP);
	if (net_confirm) {
		lay_role(ROLE_WARN);
		lay_text(SL_BODY, str(S_WIFI_SETUP_START), s->host);
		lay_str(SL_DETAIL, S_WIFI_SETUP_CONFIRM);
		lay_options(option, S_ACT_START, S_ACT_CANCEL);
	} else if (s->portal) {
		lay_str(SL_BODY, S_WIFI_SETUP_ACTIVE);
		lay_text(SL_DETAIL, str(S_WIFI_SETUP_OPEN), WIFI_SETUP_URL);
	} else {
		lay_text(SL_BODY, str(S_WIFI_SETUP_START), s->host);
		lay_ok(S_ACT_START);
	}
}

static void net_render(const struct app_state *s)
{
	lay_str(SL_OVER, S_NETWORK);
	lay_list(net_sel, NET_ITEMS, true);
	if (net_sel == NET_STATE)
		net_render_state(s);
	else
		net_render_setup(s);
}

const struct screen scr_network = {
	.enter = net_enter,
	.key = net_key,
	.render = net_render,
	.standby = true,
	.door_release = true,
};
