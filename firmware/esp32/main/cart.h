// Detergent cassette: EEPROM decoding, counter, refill. Layout: docs/hardware.md
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

#include "config.h"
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
	uint8_t full;		// 0: type unknown, no refill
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

struct cart_start {
	enum cart_use use;
	bool dosing;
	uint8_t flags;		// START flags sent
	int link_res;		// RECIPE or START result
	struct cart_info ci;
};

enum cart_op { CART_OP_READ, CART_OP_REFILL, CART_OP_START };

struct cart_snapshot {
	bool valid;		// ci holds the last successful read
	bool busy;
	struct cart_info ci;
	uint32_t done;		// requests completed
	uint8_t op;		// last completed request and its outcome
	uint8_t res;
	struct cart_start start;
};

void cart_init(void);

// Blocking, for the network task
enum cart_res cart_read(struct cart_info *ci);
enum cart_res cart_refill(struct cart_info *ci, enum config_src src);
// Uploads a custom recipe, reads and decrements the counter of a dosing cycle, then sends START with the dosing,
// prime and purge flags. CART_OK: START sent, result in out->link_res
#ifdef CONFIG_OPENRINSE_DEVTOOLS
// Adds LINK_START_PRIME/PURGE to the next start of a dosing cycle (machine tests)
void cart_force_flags(uint8_t flags);
#endif
enum cart_res cart_start(const struct cycle_sel *sel, uint8_t fill, struct cart_start *out);

// Asynchronous, for the UI; false while a request is pending. sel and fill for CART_OP_START only
bool cart_request(enum cart_op op, const struct cycle_sel *sel, uint8_t fill);
void cart_get(struct cart_snapshot *s);

const char *cart_res_str(enum cart_res res);
const char *cart_use_str(enum cart_use use);
