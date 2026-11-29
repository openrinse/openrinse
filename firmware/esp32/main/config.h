// Settings stored in NVS
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#include "cycles.h"

enum config_src {
	CONFIG_SRC_DEVICE,
	CONFIG_SRC_NETWORK,
};

enum config_key {
	CONFIG_REMOTE_START,		// network commands may start a cycle; default off
	CONFIG_DOSE_WITHOUT_CASSETTE,	// dose from external tanks without cassette; default on
	CONFIG_STANDBY_S,		// display standby after s without input, 0 = never; default 60
	CONFIG_FILL,			// LINK_FILL_NV or LINK_FILL_YV; default NV
	CONFIG_HIDDEN_CYCLES,		// bit per enum cycle_id, hidden in the cycle list; default 0
	CONFIG_COUNT,
};

void config_init(void);

unsigned config_get(enum config_key key);
esp_err_t config_set(enum config_key key, unsigned value, enum config_src src);
// 1 for two-value settings
unsigned config_max(enum config_key key);
// Name used by the control port
const char *config_name(enum config_key key);
// Control port name of a two-value setting's value ("off"/"on", "nv"/"yv"); NULL for numeric settings
const char *config_value_name(enum config_key key, unsigned value);

enum config_str {
	CONFIG_TZ,			// POSIX time zone; default "UTC0"
	CONFIG_NTP,			// NTP server; empty (default): server from DHCP, no fallback
	CONFIG_STR_COUNT,
};

#define CONFIG_STR_MAX		63

const char *config_str(enum config_str key);
const char *config_str_name(enum config_str key);
// The caller validates the value. Not synchronised: control port task only
esp_err_t config_set_str(enum config_str key, const char *v);

bool config_cycle_visible(uint8_t id);
// Most recently started cycle; the first visible cycle if it is hidden
void config_recent(struct cycle_sel *sel);
void config_set_recent(const struct cycle_sel *sel);
