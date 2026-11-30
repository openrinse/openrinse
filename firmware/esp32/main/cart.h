// Detergent cassette: EEPROM decoding, counter, rewind. Layout: docs/hardware.md
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

#include "cycles.h"
#include "link_msg.h"

#define CART_ADDR_GUID		0x01
#define CART_GUID_LEN		37
#define CART_ADDR_NAME		0x90
#define CART_ADDR_BLOCK		0xa1
#define CART_BLOCK_LEN		16
#define CART_NAME_MAX		(CART_ADDR_BLOCK - CART_ADDR_NAME)
#define CART_COUNT_XOR		0x50

struct cart_info {
	bool present;
	char guid[CART_GUID_LEN + 1];
	char name[CART_NAME_MAX + 1];
	uint8_t block[CART_BLOCK_LEN];
	uint8_t count;
	uint8_t full;		// 0: type unknown, no rewind
	bool dose_empty;	// doses at count 0 (maintenance cassette, as stock)
};

enum cart_res {
	CART_OK,
	CART_ERR_LINK,
	CART_ERR_CYCLE,
	CART_ERR_NONE,
	CART_ERR_TYPE,
	CART_ERR_WRITE,
	CART_ERR_VERIFY,
	CART_ERR_BUSY,
	CART_ERR_RECIPE,
};

enum cart_use {
	CART_USE_COUNTED,	// decremented, dosing
	CART_USE_UNCOUNTED,	// unknown type or count above full, counter unchanged, dosing
	CART_USE_EMPTY,		// counter 0, no dosing
	CART_USE_ABSENT,	// no cassette, dosing per dose_without_cassette
	CART_USE_NONE,		// cycle without doses, cassette not read
};

// Dose settings; pct only for cycles with dose_scaled
struct cart_dose {
	bool absent;		// dosing without cassette
	uint16_t pct[2];	// detergent, rinse aid
};

struct cart_start {
	enum cart_use use;
	bool dosing;
	uint8_t flags;		// START flags sent
	uint16_t dose_pct[2];	// sent with START, 100 if not scaled
	int link_res;		// RECIPE or START result
	struct cart_info ci;
};

// Blocking; commands task only
enum cart_res cart_read(struct cart_info *ci);
// src: logged with EV_CART_REWIND (enum cmd_src)
enum cart_res cart_rewind(struct cart_info *ci, uint8_t src);
// Uploads a custom recipe, reads and decrements the counter of a dosing cycle, then sends START with the dosing,
// prime and purge flags and the dose scale. CART_OK: START sent, result in out->link_res
enum cart_res cart_start(const struct cycle_sel *sel, uint8_t fill, const struct cart_dose *dose,
			 struct cart_start *out);
#ifdef CONFIG_OPENRINSE_DEVTOOLS
// Adds LINK_START_PRIME/PURGE to the next start of a dosing cycle (machine tests)
void cart_force_flags(uint8_t flags);
#endif

// NVS: a decrement left due by an ESP reset
void cart_init(void);
// Commands task, every few seconds: deferred counter decrement after the first dose
void cart_tick(void);

// Result of the last successful read, including the count after a start; any task
bool cart_last(struct cart_info *ci);

const char *cart_res_str(enum cart_res res);
const char *cart_use_str(enum cart_use use);
