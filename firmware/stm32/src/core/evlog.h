// Event log: RAM ring buffer in .noinit, kept across software and watchdog resets while its checksum is
// valid. Also holds the cycle context needed to detect a reset during a cycle.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "hw.h"

#define EVLOG_SIZE		64	// power of two

struct evlog_entry {
	uint32_t t_ms;
	uint16_t a;
	uint16_t b;
	uint8_t code;
	uint8_t phase;
	uint8_t boot;
	uint8_t reserved;
};

struct evlog_store {
	uint32_t magic;
	uint16_t head;		// number of entries written, wraps
	uint8_t boot;
	uint8_t cycle_active;
	uint8_t cycle_recipe;
	uint8_t cycle_phase;
	uint16_t count;		// entries kept, <= EVLOG_SIZE
	uint16_t id;		// set when the store is cleared
	struct evlog_entry e[EVLOG_SIZE];
	uint32_t sum;
};

extern struct evlog_store evlog_store;

// Validates or clears the store and logs the boot. Returns false if the store was invalid after a reset other
// than power-on (corrupted).
bool evlog_init(enum hw_reset_cause cause);
void evlog_add(uint8_t code, uint16_t a, uint16_t b);
void evlog_set_cycle(bool active, uint8_t recipe, uint8_t phase);
bool evlog_cycle_interrupted(uint8_t *recipe, uint8_t *phase);

uint16_t evlog_head(void);
uint16_t evlog_id(void);
uint8_t evlog_boot(void);
// Copies up to max entries starting at index from (or the oldest kept). Returns the first index copied.
uint16_t evlog_read(uint16_t from, struct evlog_entry *out, uint8_t max, uint8_t *count);
