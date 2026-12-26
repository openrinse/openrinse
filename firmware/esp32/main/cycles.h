// Wash cycles offered on the device and the network APIs. Fixed cycles are built into the STM32; custom cycles are
// built here from the stock time and temperature presets and uploaded. No ESP-IDF dependencies (host tested).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link_msg.h"

// Stored as bit positions (hidden_cycles, recent_cycle) and logged: append only.
enum cycle_id {
	CYC_DAILY,
	CYC_EXPRESS,
	CYC_GLASS,
	CYC_ECO,
	CYC_INTENSIVE,
	CYC_FRUIT,
	CYC_MAINTENANCE,
	CYC_FLUSH,
	CYC_CUSTOM,
	CYC_UV_20,
	CYC_UV_60,
	CYC_COUNT
};

struct cycle_def {
	const char *name;
	const char *key;	// API name
	uint8_t recipe;		// LINK_RCP_UPLOADED for custom
	uint16_t duration_s;	// fixed cycles: nominal, without prime or purge
	uint8_t max_temp_c;
	bool dosing;		// cassette or reservoir counted
	bool dose_scaled;	// dose settings apply: Classique cassette cycles, not Maintenance
	bool descaler;		// rinse-aid doses are descaler (Maintenance cassette)
	uint8_t doses;		// detergent taken from the reservoir, in doses of a normal cycle
};

struct cycle_sel {
	uint8_t id;
	uint8_t minutes;	// custom only
	uint8_t temp_c;		// custom only
};

#define CUSTOM_PHASES_MAX	17
#define CUSTOM_DEFAULT_MIN	60
#define CUSTOM_DEFAULT_TEMP	50

const struct cycle_def *cycle_get(uint8_t id);
// Returns -1 for an unknown key
int cycle_find(const char *key);
// Fixed cycle name for a STATUS recipe id; "Custom" for uploaded recipes
const char *cycle_recipe_name(uint8_t recipe);
// Stable name for APIs
const char *cycle_recipe_key(uint8_t recipe);

bool custom_valid(uint8_t minutes, uint8_t temp_c);
// Next preset, wrapping; the first preset for an invalid value
uint8_t custom_next_minutes(uint8_t minutes);
uint8_t custom_next_temp(uint8_t temp_c);
// Returns the phase count, 0 for an invalid preset
uint8_t custom_build(uint8_t minutes, uint8_t temp_c, struct link_phase *ph);

uint16_t cycle_duration_s(const struct cycle_sel *s);
uint8_t cycle_max_temp(const struct cycle_sel *s);
