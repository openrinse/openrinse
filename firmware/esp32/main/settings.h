// Settings schema and storage. One table describes every setting (name, type, default, range, access); the device
// UI, web UI and MQTT use it instead of setting-specific code.
//
// Values are held in RAM and returned without blocking. A change updates RAM at once and is written to NVS by the
// settings task; a failed write is logged (EV_CONFIG_STORE_FAIL) and counted in settings_store_errors().
// All functions are thread-safe.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cycles.h"
#include "uistrings.h"

enum setting_id {
	SET_FILL,			// LINK_FILL_NV (manual) or LINK_FILL_YV (supply); default NV
	SET_REMOTE_START,		// network sources may start a cycle; default off
	SET_RESERVOIR,			// dose from external reservoirs, cassette ignored; default off
	SET_IGNORE_CASSETTE,		// no cassette reading or dosing (detergent block in the machine); default off
	SET_RESERVOIR_CYCLES,		// cycles per reservoir filling; default 0
	SET_DOSE_DETERGENT_PCT,		// % of the bath doses in dose_scaled cycles, 0..LINK_DOSE_PCT_MAX; default 100
	SET_DOSE_RINSE_PCT,
	SET_DESCALER,			// enum descaler_mode: descaler cycles from the reservoir; default DESCALER_OFF
	SET_PUMP_CHECK,			// warning for a dosing pump without coast-down; default on
	SET_STANDBY_S,			// display standby after s without input, 0 = never; default 60
	SET_KEY_SOUND,			// click on key press; default on
	SET_VOLUME,			// enum volume: key click and melodies; default VOLUME_NORMAL
	SET_HIDDEN_CYCLES,		// bit per enum cycle_id, hidden in the cycle list; not all; default 0
	SET_FILL_MELODY,		// melodies: RTTTL, MELODY_OFF, or empty (default): built-in
	SET_START_MELODY,
	SET_FINISH_MELODY,
	SET_FAULT_MELODY,
	SET_ATTENTION_MELODY,
	SET_LED_MODE,			// enum led_mode; default LED_STATE
	SET_LED_COLOUR,			// static colour "#rrggbb"; default "#ffffff"
	SET_TZ,				// POSIX time zone; default "UTC0"
	SET_NTP,			// NTP server; empty (default): server from DHCP, no fallback
	SET_DND,			// do-not-disturb ranges (dnd.h): starts are held; empty (default): none
	SET_UPDATE_CONFIRM,		// installs and STM32 images need a button press; default on
	SET_UPDATE_CHECK,		// periodic release check; default on
	SET_UPDATE_REPO,		// GitHub owner/repository of releases; empty: none
	SET_UPDATE_URL,			// manifest URL, overrides the repository; empty: none
	SET_RECENT_CYCLE,		// internal: last started cycle, packed struct cycle_sel
	SET_RESERVOIR_USED,		// internal: cycles dosed since the reservoir reset
	SET_WIFI_SSID,			// internal: station SSID; empty: not provisioned
	SET_WIFI_PASS,			// internal: WPA passphrase, empty or 8..63
	SET_MQTT_URI,			// broker, mqtt:// or mqtts://; empty (default): MQTT off
	SET_MQTT_USER,
	SET_MQTT_PASS,
	SET_MQTT_PREFIX,		// Home Assistant discovery prefix; default "homeassistant"
	SET_COUNT
};

enum led_mode {
	LED_OFF,
	LED_STATIC,
	LED_STATE,			// STM32 state colours
	LED_GAMING,			// hue cycle
};

enum volume {
	VOLUME_QUIET,
	VOLUME_LOW,
	VOLUME_NORMAL,
	VOLUME_MAX,
};

// used for maintenance cycle with external reservoir
enum descaler_mode {
	DESCALER_PUMP,			// use rinse-aid pump as normal, user needs to switch reservoir to descaler before
	DESCALER_OFF,			// rinse-aid pump off, the descaler bath (first bath) uses plain water
	DESCALER_MANUAL,		// rinse-aid pump off, pauses and asks user to manually add descaler
};

enum setting_type {
	SETTING_BOOL,			// text: off/on
	SETTING_ENUM,			// text: names[value]
	SETTING_UINT,			// text: decimal
	SETTING_MASK,			// text: comma-separated bit names (hidden_cycles: cycle keys)
	SETTING_STRING,			// text: the string; "" allowed if min is 0
};

// Access flags
#define SETTING_DEVICE		0x01	// shown and changed on the device settings screen
#define SETTING_REMOTE		0x02	// changed by network sources (web UI, MQTT)
#define SETTING_CONFIRM		0x04	// network change waits for a button press on the device
#define SETTING_BOOT		0x08	// takes effect at the next boot
#define SETTING_INTERNAL	0x10	// not listed, not changed by name
#define SETTING_SECRET		0x20	// string; settings_format() gives SETTING_SECRET_SHOWN when set
#define SETTING_RESERVOIR	0x40	// applies with SET_RESERVOIR on only

#define SETTING_SECRET_SHOWN	"********"

#define SETTING_TEXT_MAX	63	// names, addresses
#define SETTING_STR_MAX		191	// longest string setting
#define MELODY_OFF		"off"
#define RESERVOIR_USED_MAX	9999
#define SETTING_ENUM_MAX	4

// Stored in the event log: append only
enum setting_src {
	SETTING_SRC_DEVICE,
	SETTING_SRC_NETWORK,
	SETTING_SRC_INTERNAL,
};

struct setting_def {
	const char *name;		// web UI, MQTT
	const char *nvs_key;		// <= 15 characters; kept when a name changes
	enum setting_type type;
	uint8_t access;
	uint8_t log_id;			// enum evlog_setting; changes of internal settings are not logged
	uint32_t def;			// numeric default
	uint32_t min, max;		// numeric range; SETTING_STRING: length range
	const char *def_str;		// SETTING_STRING default
	const char *names[SETTING_ENUM_MAX];	// SETTING_ENUM value names (text form)
	enum str_id labels[SETTING_ENUM_MAX];	// SETTING_ENUM web UI value labels; S_NONE: name
	enum str_id label;		// device and web UI label
	enum str_id hint;		// web UI hint, S_NONE: none
	enum str_id group;		// web UI group heading
};

enum settings_err {
	SETTINGS_OK = 0,
	SETTINGS_ERR_ID = -1,		// unknown id or name
	SETTINGS_ERR_ACCESS = -2,	// not changeable from this source
	SETTINGS_ERR_VALUE = -3,	// out of range or malformed text
	SETTINGS_ERR_CONFIRM = -4,	// waits for device confirmation
	SETTINGS_ERR_REFUSED = -5,	// confirmation refused: another one pending or cycle running
};

// Loads all values from NVS (defaults for missing or invalid entries) and starts the settings task
void settings_init(void);

const struct setting_def *settings_def(enum setting_id id);
// -1 for an unknown or internal name
int settings_find(const char *name);

// Numeric settings. Network changes of SETTING_CONFIRM settings: SETTINGS_ERR_ACCESS, use settings_parse()
uint32_t settings_get(enum setting_id id);
int settings_set(enum setting_id id, uint32_t value, enum setting_src src);

// String settings: copies into buf (NUL-terminated, truncated to len)
void settings_get_str(enum setting_id id, char *buf, size_t len);
int settings_set_str(enum setting_id id, const char *value, enum setting_src src);

// Text form used by the web UI and MQTT; settings_parse validates and sets. A network change of a
// SETTING_CONFIRM setting returns SETTINGS_ERR_CONFIRM and is applied after the button press (confirm.h);
// SET_UPDATE_CONFIRM to on and SET_REMOTE_START to off are applied directly.
int settings_parse(enum setting_id id, const char *text, enum setting_src src);
void settings_format(enum setting_id id, char *buf, size_t len);

// Increments on every change; for change detection by the UI and services
uint32_t settings_seq(void);
uint32_t settings_store_errors(void);

// Typed helpers
bool settings_cycle_visible(uint8_t cycle_id);
// Most recently started cycle; the first visible cycle if it is hidden
void settings_recent_cycle(struct cycle_sel *sel);
// A fixed cycle keeps the last custom time and temperature
void settings_set_recent_cycle(const struct cycle_sel *sel);
// SET_RESERVOIR_CYCLES minus the cycles dosed since the reset; negative past the configured count
int settings_reservoir_left(void);
// SET_LED_COLOUR as red, green, blue 0..255
void settings_led_colour(uint8_t rgb[3]);

const char *settings_err_str(int err);
