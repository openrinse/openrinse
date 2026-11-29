#include <string.h>

#include "esp_log.h"
#include "nvs.h"

#include "config.h"
#include "evlog.h"

static const char *TAG = "config";

#define NVS_NS			"openrinse"

struct setting {
	const char *name;
	const char *nvs_key;	// max. 15 characters
	uint8_t log_id;		// enum evlog_setting
	unsigned def;
	unsigned max;		// 1: two values, stored as u8; otherwise u32
	const char *names[2];	// two-value settings; default off/on
};

static const struct setting settings[CONFIG_COUNT] = {
	[CONFIG_REMOTE_START]		= { "remote_start", "remote_start", SETTING_REMOTE_START, 0, 1 },
	[CONFIG_DOSE_WITHOUT_CASSETTE]	= { "dose_without_cassette", "dose_no_cart", SETTING_DOSE_WITHOUT_CASSETTE,
					    1, 1 },
	[CONFIG_STANDBY_S]		= { "standby_s", "standby_s", SETTING_STANDBY_S, 60, 86400 },
	[CONFIG_FILL]			= { "fill", "fill", SETTING_FILL, LINK_FILL_NV, 1, { "nv", "yv" } },
	// all cycles hidden is the only value above max
	[CONFIG_HIDDEN_CYCLES]		= { "hidden_cycles", "hidden_cycles", SETTING_HIDDEN_CYCLES, 0,
					    (1u << CYC_COUNT) - 2 },
};

#define RECENT_KEY		"recent_cycle"
#define STR_SIZE		64

struct str_setting {
	const char *name;	// control port and NVS key
	const char *def;
	char value[STR_SIZE];
};

static struct str_setting str_settings[CONFIG_STR_COUNT] = {
	[CONFIG_TZ]	= { "tz", "UTC0" },
	[CONFIG_NTP]	= { "ntp", "" },
};

static volatile unsigned value[CONFIG_COUNT];
static volatile uint32_t recent;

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

void config_init(void)
{
	nvs_handle_t h;
	bool open = nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK;

	for (int k = 0; k < CONFIG_COUNT; k++) {
		const struct setting *s = &settings[k];
		uint8_t v8 = s->def;
		uint32_t v32 = s->def;

		if (open && s->max == 1)
			nvs_get_u8(h, s->nvs_key, &v8);
		else if (open)
			nvs_get_u32(h, s->nvs_key, &v32);
		value[k] = s->max == 1 ? v8 : v32;
		if (value[k] > s->max)
			value[k] = s->def;
	}
	struct cycle_sel def = { CYC_DAILY, CUSTOM_DEFAULT_MIN, CUSTOM_DEFAULT_TEMP };
	uint32_t r = recent_pack(&def);

	for (int k = 0; k < CONFIG_STR_COUNT; k++) {
		struct str_setting *s = &str_settings[k];
		size_t n = sizeof(s->value);

		if (!open || nvs_get_str(h, s->name, s->value, &n) != ESP_OK)
			strcpy(s->value, s->def);
	}
	if (open) {
		nvs_get_u32(h, RECENT_KEY, &r);
		nvs_close(h);
	}
	def = recent_unpack(r);
	recent = recent_pack(&def);
}

unsigned config_get(enum config_key key)
{
	return key < CONFIG_COUNT ? value[key] : 0;
}

unsigned config_max(enum config_key key)
{
	return key < CONFIG_COUNT ? settings[key].max : 0;
}

const char *config_name(enum config_key key)
{
	return key < CONFIG_COUNT ? settings[key].name : "?";
}

const char *config_value_name(enum config_key key, unsigned v)
{
	static const char *const on_off[2] = { "off", "on" };

	if (key >= CONFIG_COUNT || settings[key].max != 1)
		return NULL;
	return settings[key].names[0] ? settings[key].names[v & 1] : on_off[v & 1];
}

const char *config_str(enum config_str key)
{
	return key < CONFIG_STR_COUNT ? str_settings[key].value : "";
}

const char *config_str_name(enum config_str key)
{
	return key < CONFIG_STR_COUNT ? str_settings[key].name : "?";
}

esp_err_t config_set_str(enum config_str key, const char *v)
{
	struct str_setting *s;
	nvs_handle_t h;
	esp_err_t err;

	if (key >= CONFIG_STR_COUNT || strlen(v) >= STR_SIZE)
		return ESP_ERR_INVALID_ARG;
	s = &str_settings[key];
	err = nvs_open(NVS_NS, NVS_READWRITE, &h);
	if (err == ESP_OK) {
		err = nvs_set_str(h, s->name, v);
		if (err == ESP_OK)
			err = nvs_commit(h);
		nvs_close(h);
	}
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "%s not stored: %s", s->name, esp_err_to_name(err));
		return err;
	}
	strcpy(s->value, v);
	return ESP_OK;
}

bool config_cycle_visible(uint8_t id)
{
	return id < CYC_COUNT && !(value[CONFIG_HIDDEN_CYCLES] >> id & 1);
}

void config_recent(struct cycle_sel *sel)
{
	*sel = recent_unpack(recent);
	if (config_cycle_visible(sel->id))
		return;
	for (sel->id = 0; sel->id < CYC_COUNT - 1 && !config_cycle_visible(sel->id); sel->id++)
		;
}

// A fixed cycle keeps the last custom time and temperature
void config_set_recent(const struct cycle_sel *sel)
{
	struct cycle_sel r = recent_unpack(recent);
	uint32_t v;
	nvs_handle_t h;
	esp_err_t err;

	r.id = sel->id;
	if (sel->id == CYC_CUSTOM) {
		r.minutes = sel->minutes;
		r.temp_c = sel->temp_c;
	}
	v = recent_pack(&r);
	if (v == recent)
		return;
	recent = v;
	err = nvs_open(NVS_NS, NVS_READWRITE, &h);
	if (err == ESP_OK) {
		err = nvs_set_u32(h, RECENT_KEY, v);
		if (err == ESP_OK)
			err = nvs_commit(h);
		nvs_close(h);
	}
	if (err != ESP_OK)
		ESP_LOGE(TAG, "recent cycle not stored: %s", esp_err_to_name(err));
}

esp_err_t config_set(enum config_key key, unsigned v, enum config_src src)
{
	nvs_handle_t h;
	esp_err_t err;

	if (key >= CONFIG_COUNT || v > settings[key].max)
		return ESP_ERR_INVALID_ARG;
	err = nvs_open(NVS_NS, NVS_READWRITE, &h);
	if (err == ESP_OK) {
		if (settings[key].max == 1)
			err = nvs_set_u8(h, settings[key].nvs_key, v);
		else
			err = nvs_set_u32(h, settings[key].nvs_key, v);
		if (err == ESP_OK)
			err = nvs_commit(h);
		nvs_close(h);
	}
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "%s not stored: %s", settings[key].name, esp_err_to_name(err));
		return err;
	}
	value[key] = v;
	evlog_esp(EV_CONFIG, (uint32_t)settings[key].log_id << 24 | v, src);
	return ESP_OK;
}
