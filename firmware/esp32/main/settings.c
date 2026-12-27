#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#include "app.h"
#include "board.h"
#include "confirm.h"
#include "cycles.h"
#include "dnd.h"
#include "evlog.h"
#include "lock.h"
#include "rtttl.h"
#include "mqtt_ha.h"
#include "settings.h"
#include "update.h"
#include "wallclock.h"
#include "wifi.h"

static const char *TAG = "settings";

#define NVS_NS			"openrinse"
#define STR_POOL		1728	// sum of string max + 1
#define HIDDEN_MAX		((1u << CYC_COUNT) - 2)	// all cycles hidden is the only value above
#define RESERVOIR_CYCLES_MAX	999 // good for over 4 liters of detergent at standard dose, should be fine
#define RECENT_DEFAULT		(CYC_DAILY | CUSTOM_DEFAULT_MIN << 8 | CUSTOM_DEFAULT_TEMP << 16)

static const struct setting_def defs[SET_COUNT] = {
	[SET_FILL] = {
		.name = "fill", .nvs_key = "fill", .type = SETTING_ENUM,
		.access = SETTING_DEVICE | SETTING_REMOTE, .log_id = EVLOG_SET_FILL,
		.def = LINK_FILL_NV, .max = LINK_FILL_YV, .names = { "nv", "yv" },
		.labels = { S_FILL_MANUAL, S_FILL_SUPPLY },
		.label = S_SET_FILL, .hint = S_SET_FILL_HINT,
		.group = S_GRP_MACHINE,
	},
	[SET_REMOTE_START] = {
		.name = "remote_start", .nvs_key = "remote_start", .type = SETTING_BOOL,
		.access = SETTING_DEVICE | SETTING_REMOTE | SETTING_CONFIRM, .log_id = EVLOG_SET_REMOTE_START,
		.def = 0, .max = 1,
		.label = S_SET_REMOTE_START, .hint = S_SET_REMOTE_START_HINT,
		.group = S_GRP_MACHINE,
	},
	[SET_RESERVOIR] = {
		.name = "reservoir", .nvs_key = "reservoir", .type = SETTING_BOOL,
		.access = SETTING_DEVICE | SETTING_REMOTE, .log_id = EVLOG_SET_RESERVOIR,
		.def = 0, .max = 1,
		.label = S_SET_RESERVOIR, .hint = S_SET_RESERVOIR_HINT,
		.group = S_GRP_DOSING,
	},
	[SET_IGNORE_CASSETTE] = {
		.name = "ignore_cassette", .nvs_key = "ignore_cart", .type = SETTING_BOOL,
		.access = SETTING_DEVICE | SETTING_REMOTE, .log_id = EVLOG_SET_IGNORE_CASSETTE,
		.def = 0, .max = 1,
		.label = S_SET_IGNORE_CASSETTE, .hint = S_SET_IGNORE_CASSETTE_HINT,
		.group = S_GRP_DOSING,
	},
	[SET_RESERVOIR_CYCLES] = {
		.name = "reservoir_cycles", .nvs_key = "res_cycles", .type = SETTING_UINT,
		.access = SETTING_REMOTE | SETTING_RESERVOIR, .log_id = EVLOG_SET_RESERVOIR_CYCLES,
		.def = 0, .max = RESERVOIR_CYCLES_MAX,
		.label = S_SET_RESERVOIR_CYCLES, .hint = S_SET_RESERVOIR_CYCLES_HINT,
		.group = S_GRP_DOSING,
	},
	[SET_DOSE_DETERGENT_PCT] = {
		.name = "detergent_percent", .nvs_key = "det_pct", .type = SETTING_UINT,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_DOSE_DETERGENT_PCT,
		.def = 100, .max = LINK_DOSE_PCT_MAX,
		.label = S_SET_DOSE_DETERGENT, .hint = S_SET_DOSE_PCT_HINT,
		.group = S_GRP_DOSING,
	},
	[SET_DOSE_RINSE_PCT] = {
		.name = "rinse_aid_percent", .nvs_key = "rinse_pct", .type = SETTING_UINT,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_DOSE_RINSE_PCT,
		.def = 100, .max = LINK_DOSE_PCT_MAX,
		.label = S_SET_DOSE_RINSE, .hint = S_SET_DOSE_PCT_HINT,
		.group = S_GRP_DOSING,
	},
	[SET_DESCALER] = {
		.name = "descaler", .nvs_key = "descaler", .type = SETTING_ENUM,
		.access = SETTING_REMOTE | SETTING_RESERVOIR, .log_id = EVLOG_SET_DESCALER,
		.def = DESCALER_OFF, .max = DESCALER_MANUAL, .names = { "pump", "off", "manual" },
		.labels = { S_DESCALER_PUMP, S_DESCALER_OFF, S_DESCALER_MANUAL },
		.label = S_SET_DESCALER, .hint = S_SET_DESCALER_HINT,
		.group = S_GRP_DOSING,
	},
	[SET_PUMP_CHECK] = {
		.name = "pump_check", .nvs_key = "pump_check", .type = SETTING_BOOL,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_PUMP_CHECK,
		.def = 1, .max = 1,
		.label = S_SET_PUMP_CHECK, .hint = S_SET_PUMP_CHECK_HINT,
		.group = S_GRP_DOSING,
	},
	[SET_STANDBY_S] = {
		.name = "standby_s", .nvs_key = "standby_s", .type = SETTING_UINT,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_STANDBY_S,
		.def = 60, .max = 86400,
		.label = S_SET_STANDBY, .hint = S_SET_STANDBY_HINT,
		.group = S_GRP_DISPLAY,
	},
	[SET_KEY_SOUND] = {
		.name = "key_sound", .nvs_key = "key_sound", .type = SETTING_BOOL,
		.access = SETTING_DEVICE | SETTING_REMOTE, .log_id = EVLOG_SET_KEY_SOUND,
		.def = 1, .max = 1,
		.label = S_SET_KEY_SOUND, .hint = S_SET_KEY_SOUND_HINT,
		.group = S_GRP_DISPLAY,
	},
	[SET_VOLUME] = {
		.name = "volume", .nvs_key = "volume", .type = SETTING_ENUM,
		.access = SETTING_DEVICE | SETTING_REMOTE, .log_id = EVLOG_SET_VOLUME,
		.def = VOLUME_NORMAL, .max = VOLUME_MAX, .names = { "quiet", "low", "normal", "max" },
		.labels = { S_VOLUME_QUIET, S_VOLUME_LOW, S_VOLUME_NORMAL, S_VOLUME_MAX },
		.label = S_SET_VOLUME, .hint = S_SET_VOLUME_HINT,
		.group = S_GRP_DISPLAY,
	},
	[SET_HIDDEN_CYCLES] = {
		.name = "hidden_cycles", .nvs_key = "hidden_cyc", .type = SETTING_MASK,
		.access = SETTING_DEVICE | SETTING_REMOTE, .log_id = EVLOG_SET_HIDDEN_CYCLES,
		.def = 0, .max = HIDDEN_MAX,
		.label = S_SET_HIDDEN_CYCLES, .hint = S_NONE,
		.group = S_GRP_MACHINE,
	},
	[SET_FILL_MELODY] = {
		.name = "fill_melody", .nvs_key = "fill_melody", .type = SETTING_STRING,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_FILL_MELODY,
		.min = 0, .max = SETTING_STR_MAX, .def_str = "",
		.label = S_SET_FILL_MELODY, .hint = S_SET_MELODY_HINT,
		.group = S_GRP_DISPLAY,
	},
	[SET_START_MELODY] = {
		.name = "start_melody", .nvs_key = "start_melody", .type = SETTING_STRING,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_START_MELODY,
		.min = 0, .max = SETTING_STR_MAX, .def_str = "",
		.label = S_SET_START_MELODY, .hint = S_SET_MELODY_HINT,
		.group = S_GRP_DISPLAY,
	},
	[SET_FINISH_MELODY] = {
		.name = "finish_melody", .nvs_key = "finish_melody", .type = SETTING_STRING,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_FINISH_MELODY,
		.min = 0, .max = SETTING_STR_MAX, .def_str = "",
		.label = S_SET_FINISH_MELODY, .hint = S_SET_MELODY_HINT,
		.group = S_GRP_DISPLAY,
	},
	[SET_FAULT_MELODY] = {
		.name = "fault_melody", .nvs_key = "fault_melody", .type = SETTING_STRING,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_FAULT_MELODY,
		.min = 0, .max = SETTING_STR_MAX, .def_str = "",
		.label = S_SET_FAULT_MELODY, .hint = S_SET_MELODY_HINT,
		.group = S_GRP_DISPLAY,
	},
	[SET_ATTENTION_MELODY] = {
		.name = "attention_melody", .nvs_key = "attn_melody", .type = SETTING_STRING,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_ATTENTION_MELODY,
		.min = 0, .max = SETTING_STR_MAX, .def_str = "",
		.label = S_SET_ATTENTION_MELODY, .hint = S_SET_MELODY_HINT,
		.group = S_GRP_DISPLAY,
	},
	[SET_LED_MODE] = {
		.name = "led_mode", .nvs_key = "led_mode", .type = SETTING_ENUM,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_LED_MODE,
		.def = LED_STATE, .max = LED_GAMING, .names = { "off", "static", "state", "gaming" },
		.labels = { S_LED_OFF, S_LED_STATIC, S_LED_STATE, S_LED_GAMING },
		.label = S_SET_LED_MODE, .hint = S_SET_LED_MODE_HINT,
		.group = S_GRP_LIGHT,
	},
	[SET_LED_COLOUR] = {
		.name = "led_colour", .nvs_key = "led_colour", .type = SETTING_STRING,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_LED_COLOUR,
		.min = 7, .max = 7, .def_str = "#ffffff",
		.label = S_SET_LED_COLOUR, .hint = S_SET_LED_COLOUR_HINT,
		.group = S_GRP_LIGHT,
	},
	[SET_TZ] = {
		.name = "tz", .nvs_key = "tz", .type = SETTING_STRING,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_TZ,
		.min = 1, .max = SETTING_TEXT_MAX, .def_str = "UTC0",
		.label = S_SET_TZ, .hint = S_SET_TZ_HINT,
		.group = S_GRP_TIME,
	},
	[SET_NTP] = {
		.name = "ntp", .nvs_key = "ntp", .type = SETTING_STRING,
		.access = SETTING_REMOTE | SETTING_BOOT, .log_id = EVLOG_SET_NTP,
		.min = 0, .max = SETTING_TEXT_MAX, .def_str = "",
		.label = S_SET_NTP, .hint = S_SET_NTP_HINT,
		.group = S_GRP_TIME,
	},
	[SET_DND] = {
		.name = "dnd", .nvs_key = "dnd", .type = SETTING_STRING,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_DND,
		.min = 0, .max = DND_TEXT_MAX, .def_str = "",
		.label = S_SET_DND, .hint = S_SET_DND_HINT,
		.group = S_GRP_TIME,
	},
	[SET_UPDATE_CONFIRM] = {
		.name = "update_confirm", .nvs_key = "upd_confirm", .type = SETTING_BOOL,
		.access = SETTING_DEVICE | SETTING_REMOTE | SETTING_CONFIRM, .log_id = EVLOG_SET_UPDATE_CONFIRM,
		.def = 1, .max = 1,
		.label = S_SET_UPDATE_CONFIRM, .hint = S_SET_UPDATE_CONFIRM_HINT,
		.group = S_GRP_UPDATE,
	},
	[SET_UPDATE_CHECK] = {
		.name = "update_check", .nvs_key = "upd_check", .type = SETTING_BOOL,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_UPDATE_CHECK,
		.def = 1, .max = 1,
		.label = S_SET_UPDATE_CHECK, .hint = S_SET_UPDATE_CHECK_HINT,
		.group = S_GRP_UPDATE,
	},
	[SET_UPDATE_REPO] = {
		.name = "update_repo", .nvs_key = "upd_repo", .type = SETTING_STRING,
		.access = SETTING_REMOTE | SETTING_CONFIRM, .log_id = EVLOG_SET_UPDATE_REPO,
		.min = 0, .max = SETTING_TEXT_MAX, .def_str = "openrinse/openrinse",
		.label = S_SET_UPDATE_REPO, .hint = S_SET_UPDATE_REPO_HINT,
		.group = S_GRP_UPDATE,
	},
	[SET_UPDATE_URL] = {
		.name = "update_url", .nvs_key = "upd_url", .type = SETTING_STRING,
		.access = SETTING_REMOTE | SETTING_CONFIRM, .log_id = EVLOG_SET_UPDATE_URL,
		.min = 0, .max = SETTING_STR_MAX, .def_str = "",
		.label = S_SET_UPDATE_URL, .hint = S_SET_UPDATE_URL_HINT,
		.group = S_GRP_UPDATE,
	},
	[SET_RECENT_CYCLE] = {
		.name = "recent_cycle", .nvs_key = "recent_cyc", .type = SETTING_UINT,
		.access = SETTING_INTERNAL, .log_id = EVLOG_SET_RECENT_CYCLE,
		.def = RECENT_DEFAULT, .max = 0xffffff,
	},
	[SET_RESERVOIR_USED] = {
		.name = "reservoir_used", .nvs_key = "res_used", .type = SETTING_UINT,
		.access = SETTING_INTERNAL, .log_id = EVLOG_SET_RESERVOIR_USED,
		.def = 0, .max = RESERVOIR_USED_MAX,
	},
	[SET_WIFI_SSID] = {
		.name = "wifi_ssid", .nvs_key = "wifi_ssid", .type = SETTING_STRING,
		.access = SETTING_INTERNAL, .log_id = EVLOG_SET_WIFI_SSID,
		.min = 0, .max = WIFI_SSID_MAX, .def_str = "",
	},
	[SET_WIFI_PASS] = {
		.name = "wifi_pass", .nvs_key = "wifi_pass", .type = SETTING_STRING,
		.access = SETTING_INTERNAL, .log_id = EVLOG_SET_WIFI_PASS,
		.min = 0, .max = WIFI_PASS_MAX, .def_str = "",
	},
	[SET_MQTT_URI] = {
		.name = "mqtt_uri", .nvs_key = "mqtt_uri", .type = SETTING_STRING,
		.access = SETTING_REMOTE | SETTING_CONFIRM, .log_id = EVLOG_SET_MQTT_URI,
		.min = 0, .max = SETTING_TEXT_MAX, .def_str = "",
		.label = S_SET_MQTT_URI, .hint = S_SET_MQTT_URI_HINT,
		.group = S_GRP_MQTT,
	},
	[SET_MQTT_USER] = {
		.name = "mqtt_user", .nvs_key = "mqtt_user", .type = SETTING_STRING,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_MQTT_USER,
		.min = 0, .max = SETTING_TEXT_MAX, .def_str = "",
		.label = S_SET_MQTT_USER, .hint = S_NONE,
		.group = S_GRP_MQTT,
	},
	[SET_MQTT_PASS] = {
		.name = "mqtt_pass", .nvs_key = "mqtt_pass", .type = SETTING_STRING,
		.access = SETTING_REMOTE | SETTING_SECRET, .log_id = EVLOG_SET_MQTT_PASS,
		.min = 0, .max = SETTING_TEXT_MAX, .def_str = "",
		.label = S_SET_MQTT_PASS, .hint = S_NONE,
		.group = S_GRP_MQTT,
	},
	[SET_MQTT_PREFIX] = {
		.name = "mqtt_prefix", .nvs_key = "mqtt_prefix", .type = SETTING_STRING,
		.access = SETTING_REMOTE, .log_id = EVLOG_SET_MQTT_PREFIX,
		.min = 1, .max = MQTT_PREFIX_MAX, .def_str = "homeassistant",
		.label = S_SET_MQTT_PREFIX, .hint = S_SET_MQTT_PREFIX_HINT,
		.group = S_GRP_MQTT,
	},
};

_Static_assert(SET_COUNT <= 64, "dirty mask");

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t num[SET_COUNT];
static char pool[STR_POOL];
static char *strs[SET_COUNT];
static uint64_t dirty;
static uint32_t seq;
static uint32_t store_errors;
static TaskHandle_t task;

static bool valid_id(enum setting_id id)
{
	return (unsigned)id < SET_COUNT;
}

static bool is_str(enum setting_id id)
{
	return defs[id].type == SETTING_STRING;
}

static bool num_valid(const struct setting_def *d, uint32_t v)
{
	return v >= d->min && v <= d->max;
}

// "#rrggbb"; rgb optional
static bool colour_parse(const char *s, uint8_t rgb[3])
{
	char *end;
	unsigned long v;

	if (strlen(s) != 7 || s[0] != '#' || !isxdigit((unsigned char)s[1]))
		return false;
	v = strtoul(s + 1, &end, 16);
	if (*end)
		return false;
	for (int i = 0; rgb && i < 3; i++)
		rgb[i] = v >> (16 - 8 * i) & 0xff;
	return true;
}

static bool str_valid(enum setting_id id, const char *s)
{
	size_t n = strlen(s);

	if (n < defs[id].min || n > defs[id].max)
		return false;
	switch (id) {
	case SET_TZ:
		return wallclock_tz_valid(s);
	case SET_NTP:
		return wallclock_server_valid(s);
	case SET_DND:
		return dnd_valid(s);
	case SET_WIFI_PASS:
		return wifi_pass_valid(s);
	case SET_MQTT_URI:
		return mqtt_uri_valid(s);
	case SET_MQTT_PREFIX:
		return mqtt_prefix_valid(s);
	case SET_UPDATE_REPO:
		return update_repo_valid(s);
	case SET_UPDATE_URL:
		return update_url_valid(s);
	case SET_LED_COLOUR:
		return colour_parse(s, NULL);
	case SET_START_MELODY:
	case SET_FILL_MELODY:
	case SET_FINISH_MELODY:
	case SET_FAULT_MELODY:
	case SET_ATTENTION_MELODY:
		return !n || !strcmp(s, MELODY_OFF) || rtttl_check(s);
	default:
		return true;
	}
}

static bool access_ok(const struct setting_def *d, enum setting_src src)
{
	switch (src) {
	case SETTING_SRC_DEVICE:
		return d->access & SETTING_DEVICE;
	case SETTING_SRC_NETWORK:
		return d->access & SETTING_REMOTE;
	default:
		return true;
	}
}

static uint32_t recent_pack(const struct cycle_sel *s)
{
	return s->id | (uint32_t)s->minutes << 8 | (uint32_t)s->temp_c << 16;
}

static struct cycle_sel recent_unpack(uint32_t v)
{
	struct cycle_sel s = { v & 0xff, v >> 8 & 0xff, v >> 16 & 0xff };

	if (s.id >= CYC_COUNT)
		s.id = CYC_DAILY;
	if (!custom_valid(s.minutes, s.temp_c)) {
		s.minutes = CUSTOM_DEFAULT_MIN;
		s.temp_c = CUSTOM_DEFAULT_TEMP;
	}
	return s;
}

static esp_err_t write(nvs_handle_t h, enum setting_id id)
{
	const struct setting_def *d = &defs[id];
	char s[SETTING_STR_MAX + 1];

	switch (d->type) {
	case SETTING_STRING:
		settings_get_str(id, s, sizeof(s));
		return nvs_set_str(h, d->nvs_key, s);
	case SETTING_BOOL:
	case SETTING_ENUM:
		return nvs_set_u8(h, d->nvs_key, settings_get(id));
	default:
		return nvs_set_u32(h, d->nvs_key, settings_get(id));
	}
}

static void store_failed(enum setting_id id, esp_err_t err)
{
	LOCKED(store_errors++);
	ESP_LOGE(TAG, "%s not stored: %s", defs[id].name, esp_err_to_name(err));
	evlog_esp(EV_CONFIG_STORE_FAIL, defs[id].log_id, (uint32_t)err);
	app_changed();
}

static void store(uint64_t ids)
{
	esp_err_t res[SET_COUNT] = { 0 };
	nvs_handle_t h;
	esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);

	for (int id = 0; id < SET_COUNT && err == ESP_OK; id++)
		if (ids >> id & 1)
			res[id] = write(h, id);
	if (err == ESP_OK) {
		err = nvs_commit(h);
		nvs_close(h);
	}
	for (int id = 0; id < SET_COUNT; id++)
		if (ids >> id & 1 && (err != ESP_OK || res[id] != ESP_OK))
			store_failed(id, err != ESP_OK ? err : res[id]);
}

// Repeated changes of a setting before its write are coalesced into one write
static void settings_task(void *arg)
{
	for (;;) {
		uint64_t ids;

		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
		LOCKED(ids = dirty; dirty = 0);
		if (ids)
			store(ids);
	}
}

static void changed(enum setting_id id, uint32_t log_value, enum setting_src src)
{
	const struct setting_def *d = &defs[id];

	LOCKED(seq++; dirty |= 1ull << id);
	xTaskNotifyGive(task);
	if (!(d->access & SETTING_INTERNAL))
		evlog_esp(EV_CONFIG, (uint32_t)d->log_id << 24 | (log_value & 0xffffff), src);
	if (id == SET_UPDATE_REPO || id == SET_UPDATE_URL)
		update_source_changed();
	app_changed();
}

static void load(nvs_handle_t h, bool open, enum setting_id id)
{
	const struct setting_def *d = &defs[id];
	uint32_t v32;
	uint8_t v8;

	num[id] = d->def;
	if (is_str(id)) {
		char *s = strs[id];
		size_t n = d->max + 1;

		if (!open || nvs_get_str(h, d->nvs_key, s, &n) != ESP_OK || !str_valid(id, s))
			strcpy(s, d->def_str);
		return;
	}
	if (!open)
		return;
	if (d->type == SETTING_BOOL || d->type == SETTING_ENUM) {
		if (nvs_get_u8(h, d->nvs_key, &v8) != ESP_OK)
			return;
		v32 = v8;
	} else if (nvs_get_u32(h, d->nvs_key, &v32) != ESP_OK) {
		return;
	}
	if (num_valid(d, v32))
		num[id] = v32;
}

void settings_init(void)
{
	nvs_handle_t h;
	bool open = nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK;
	struct cycle_sel r;
	size_t used = 0;

	for (int id = 0; id < SET_COUNT; id++) {
		if (is_str(id)) {
			assert(defs[id].max <= SETTING_STR_MAX && used + defs[id].max + 1 <= STR_POOL);
			strs[id] = pool + used;
			used += defs[id].max + 1;
		}
		load(h, open, id);
	}
	if (open)
		nvs_close(h);
	r = recent_unpack(num[SET_RECENT_CYCLE]);
	num[SET_RECENT_CYCLE] = recent_pack(&r);
	xTaskCreatePinnedToCore(settings_task, "settings", 3072, NULL, PRIO_SETTINGS, &task, CORE_NET);
}

const struct setting_def *settings_def(enum setting_id id)
{
	return valid_id(id) ? &defs[id] : NULL;
}

int settings_find(const char *name)
{
	for (int id = 0; id < SET_COUNT; id++)
		if (!(defs[id].access & SETTING_INTERNAL) && !strcmp(defs[id].name, name))
			return id;
	return -1;
}

uint32_t settings_get(enum setting_id id)
{
	uint32_t v = 0;

	if (valid_id(id) && !is_str(id))
		LOCKED(v = num[id]);
	return v;
}

// Network changes of SETTING_CONFIRM settings only through settings_parse()
static bool unconfirmed(enum setting_id id, enum setting_src src)
{
	return src == SETTING_SRC_NETWORK && (defs[id].access & SETTING_CONFIRM);
}

static int set_num(enum setting_id id, uint32_t value, enum setting_src src)
{
	bool same;

	if (!valid_id(id) || is_str(id))
		return SETTINGS_ERR_ID;
	if (!access_ok(&defs[id], src))
		return SETTINGS_ERR_ACCESS;
	if (!num_valid(&defs[id], value))
		return SETTINGS_ERR_VALUE;
	LOCKED(same = num[id] == value; num[id] = value);
	if (!same)
		changed(id, value, src);
	return SETTINGS_OK;
}

int settings_set(enum setting_id id, uint32_t value, enum setting_src src)
{
	if (valid_id(id) && unconfirmed(id, src))
		return SETTINGS_ERR_ACCESS;
	return set_num(id, value, src);
}

void settings_get_str(enum setting_id id, char *buf, size_t len)
{
	if (!len)
		return;
	buf[0] = 0;
	if (valid_id(id) && is_str(id))
		LOCKED(strlcpy(buf, strs[id], len));
}

static int set_str(enum setting_id id, const char *value, enum setting_src src)
{
	bool same;
	char *s;

	if (!valid_id(id) || !is_str(id))
		return SETTINGS_ERR_ID;
	if (!access_ok(&defs[id], src))
		return SETTINGS_ERR_ACCESS;
	if (!str_valid(id, value))
		return SETTINGS_ERR_VALUE;
	s = strs[id];
	LOCKED(same = !strcmp(s, value); strcpy(s, value));
	if (!same)
		changed(id, strlen(value), src);
	return SETTINGS_OK;
}

int settings_set_str(enum setting_id id, const char *value, enum setting_src src)
{
	if (valid_id(id) && unconfirmed(id, src))
		return SETTINGS_ERR_ACCESS;
	return set_str(id, value, src);
}

static int parse_num(const char *text, uint32_t *v)
{
	char *end;

	if (!text[0] || text[0] == '-')
		return SETTINGS_ERR_VALUE;
	*v = strtoul(text, &end, 0);
	return *end ? SETTINGS_ERR_VALUE : SETTINGS_OK;
}

static const char *mask_name(const struct setting_def *d, unsigned bit)
{
	return d == &defs[SET_HIDDEN_CYCLES] && bit < CYC_COUNT ? cycle_get(bit)->key : NULL;
}

// Comma-separated bit names, empty for none
static int parse_mask(const struct setting_def *d, const char *text, uint32_t *v)
{
	*v = 0;
	while (*text) {
		size_t n = strcspn(text, ",");
		unsigned bit;

		for (bit = 0; bit < 32; bit++) {
			const char *name = mask_name(d, bit);

			if (name && strlen(name) == n && !strncmp(text, name, n))
				break;
		}
		if (bit == 32)
			return SETTINGS_ERR_VALUE;
		*v |= 1u << bit;
		text += n;
		if (*text == ',')
			text++;
	}
	return SETTINGS_OK;
}

// Numeric types; range checked by set_num()
static int parse_value(const struct setting_def *d, const char *text, uint32_t *v)
{
	switch (d->type) {
	case SETTING_BOOL:
		if (!strcmp(text, "on"))
			*v = 1;
		else if (!strcmp(text, "off"))
			*v = 0;
		else
			return SETTINGS_ERR_VALUE;
		return SETTINGS_OK;
	case SETTING_ENUM:
		for (*v = 0; *v <= d->max && *v < SETTING_ENUM_MAX; (*v)++)
			if (d->names[*v] && !strcmp(text, d->names[*v]))
				return SETTINGS_OK;
		return SETTINGS_ERR_VALUE;
	case SETTING_MASK:
		return parse_mask(d, text, v);
	default:
		return parse_num(text, v);
	}
}

static int apply(enum setting_id id, const char *text, enum setting_src src)
{
	uint32_t v = 0;
	int err;

	if (is_str(id))
		return set_str(id, text, src);
	err = parse_value(&defs[id], text, &v);
	return err ? err : set_num(id, v, src);
}

struct pending_change {
	enum setting_id id;
	char text[SETTING_STR_MAX + 1];
};

static void change_confirmed(bool confirmed, void *arg)
{
	struct pending_change *p = arg;

	if (confirmed)
		apply(p->id, p->text, SETTING_SRC_NETWORK);
	free(p);
}

// Turning the confirmation on is applied without one
static bool needs_confirm(enum setting_id id, const char *text)
{
	char cur[SETTING_STR_MAX + 1];
	uint32_t v;

	if (is_str(id)) {
		settings_get_str(id, cur, sizeof(cur));
		return strcmp(cur, text);
	}
	parse_value(&defs[id], text, &v);
	if (v == settings_get(id))
		return false;
	// The safe direction applies directly
	return !(id == SET_UPDATE_CONFIRM && v) && !(id == SET_REMOTE_START && !v);
}

static int request_confirm(enum setting_id id, const char *text)
{
	const struct setting_def *d = &defs[id];
	char detail[CONFIRM_DETAIL_MAX];
	struct pending_change *p;
	uint32_t v;

	if (is_str(id) ? !str_valid(id, text) : parse_value(d, text, &v) || !num_valid(d, v))
		return SETTINGS_ERR_VALUE;
	if (!needs_confirm(id, text))
		return apply(id, text, SETTING_SRC_NETWORK);
	p = malloc(sizeof(*p));
	if (!p)
		return SETTINGS_ERR_REFUSED;
	p->id = id;
	strlcpy(p->text, text, sizeof(p->text));
	snprintf(detail, sizeof(detail), "%s: %s", str(d->label), d->access & SETTING_SECRET ? SETTING_SECRET_SHOWN : text);
	if (confirm_request(CONFIRM_SETTING, detail, change_confirmed, p) != CONFIRM_OK) {
		free(p);
		return SETTINGS_ERR_REFUSED;
	}
	return SETTINGS_ERR_CONFIRM;
}

int settings_parse(enum setting_id id, const char *text, enum setting_src src)
{
	const struct setting_def *d = settings_def(id);

	if (!d)
		return SETTINGS_ERR_ID;
	if (!access_ok(d, src))
		return SETTINGS_ERR_ACCESS;
	if (src == SETTING_SRC_NETWORK && (d->access & SETTING_CONFIRM))
		return request_confirm(id, text);
	return apply(id, text, src);
}

void settings_format(enum setting_id id, char *buf, size_t len)
{
	const struct setting_def *d = settings_def(id);
	uint32_t v = settings_get(id);

	if (!len)
		return;
	if (!d) {
		buf[0] = 0;
		return;
	}
	switch (d->type) {
	case SETTING_STRING:
		settings_get_str(id, buf, len);
		if ((d->access & SETTING_SECRET) && buf[0])
			snprintf(buf, len, "%s", SETTING_SECRET_SHOWN);
		break;
	case SETTING_BOOL:
		snprintf(buf, len, "%s", v ? "on" : "off");
		break;
	case SETTING_ENUM:
		snprintf(buf, len, "%s", v < SETTING_ENUM_MAX && d->names[v] ? d->names[v] : "?");
		break;
	case SETTING_MASK:
		buf[0] = 0;
		for (unsigned bit = 0; bit < 32; bit++) {
			if (!(v >> bit & 1) || !mask_name(d, bit))
				continue;
			if (buf[0])
				strlcat(buf, ",", len);
			strlcat(buf, mask_name(d, bit), len);
		}
		break;
	default:
		snprintf(buf, len, "%lu", (unsigned long)v);
		break;
	}
}

uint32_t settings_seq(void)
{
	uint32_t v;

	LOCKED(v = seq);
	return v;
}

uint32_t settings_store_errors(void)
{
	uint32_t v;

	LOCKED(v = store_errors);
	return v;
}

bool settings_cycle_visible(uint8_t cycle_id)
{
	return cycle_id < CYC_COUNT && !(settings_get(SET_HIDDEN_CYCLES) >> cycle_id & 1);
}

void settings_recent_cycle(struct cycle_sel *sel)
{
	*sel = recent_unpack(settings_get(SET_RECENT_CYCLE));
	if (settings_cycle_visible(sel->id))
		return;
	for (sel->id = 0; sel->id < CYC_COUNT - 1 && !settings_cycle_visible(sel->id); sel->id++)
		;
}

void settings_set_recent_cycle(const struct cycle_sel *sel)
{
	struct cycle_sel r = recent_unpack(settings_get(SET_RECENT_CYCLE));

	r.id = sel->id;
	if (sel->id == CYC_CUSTOM) {
		r.minutes = sel->minutes;
		r.temp_c = sel->temp_c;
	}
	settings_set(SET_RECENT_CYCLE, recent_pack(&r), SETTING_SRC_INTERNAL);
}

int settings_reservoir_left(void)
{
	return (int)settings_get(SET_RESERVOIR_CYCLES) - (int)settings_get(SET_RESERVOIR_USED);
}

const char *settings_err_str(int err)
{
	switch (err) {
	case SETTINGS_OK:
		return "OK";
	case SETTINGS_ERR_ID:
		return "unknown setting";
	case SETTINGS_ERR_ACCESS:
		return "not changeable from this source";
	case SETTINGS_ERR_VALUE:
		return "invalid value";
	case SETTINGS_ERR_CONFIRM:
		return "waits for confirmation on the device";
	case SETTINGS_ERR_REFUSED:
		return "confirmation refused: another one pending or cycle running";
	}
	return "?";
}

void settings_led_colour(uint8_t rgb[3])
{
	char s[8];

	settings_get_str(SET_LED_COLOUR, s, sizeof(s));
	if (!colour_parse(s, rgb))
		rgb[0] = rgb[1] = rgb[2] = 0xff;
}
