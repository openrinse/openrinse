// Compatibility layer for ui.c on settings and commands; removed when the UI moves to the new interfaces
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#include "cart.h"
#include "cycles.h"

// Values equal enum setting_src and enum setting_id (checked in config.c)
enum config_src {
	CONFIG_SRC_DEVICE,
	CONFIG_SRC_NETWORK,
};

enum config_key {
	CONFIG_FILL,
	CONFIG_REMOTE_START,
	CONFIG_DOSE_WITHOUT_CASSETTE,
	CONFIG_STANDBY_S,
	CONFIG_HIDDEN_CYCLES,
};

unsigned config_get(enum config_key key);
esp_err_t config_set(enum config_key key, unsigned value, enum config_src src);
unsigned config_max(enum config_key key);
const char *config_name(enum config_key key);
// NULL for numeric settings
const char *config_value_name(enum config_key key, unsigned value);

bool config_cycle_visible(uint8_t id);
void config_recent(struct cycle_sel *sel);
void config_set_recent(const struct cycle_sel *sel);

enum cart_op { CART_OP_READ, CART_OP_REFILL, CART_OP_START };

struct cart_snapshot {
	bool valid;		// ci holds the last successful read
	bool busy;
	struct cart_info ci;
	uint32_t done;		// changes when a device request completed
	uint8_t op;		// last completed device request and its outcome
	uint8_t res;
	struct cart_start start;
};

// Device requests through the commands task; false if refused or a command is pending
bool cart_request(enum cart_op op, const struct cycle_sel *sel, uint8_t fill);
void cart_get(struct cart_snapshot *s);
