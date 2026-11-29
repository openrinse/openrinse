// Device confirmation: one pending request, decided by a button press on the device or rejected after
// CONFIRM_TIMEOUT_S. Requests are refused while a cycle runs; a cycle start cancels a pending request.
//
// The requester's callback runs once in the confirm task, after the request is cleared; it may block. All
// functions are thread-safe and do not block.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define CONFIRM_TIMEOUT_S	600
#define CONFIRM_DETAIL_MAX	48

enum confirm_type {
	CONFIRM_NONE,
	CONFIRM_UPDATE,			// install a received ESP image
	CONFIRM_SETTING,		// network change of a SETTING_CONFIRM setting
	CONFIRM_STM32_IMAGE,		// devtools: uploaded STM32 image
};

// Stored in the log (EV_CONFIRM): append only
enum confirm_result {
	CONFIRM_IDLE,			// no request finished since boot
	CONFIRM_PENDING,
	CONFIRM_CONFIRMED,
	CONFIRM_REJECTED,
	CONFIRM_EXPIRED,
	CONFIRM_CANCELLED,		// cycle started
};

enum confirm_err {
	CONFIRM_OK,
	CONFIRM_ERR_BUSY,		// another request is pending
	CONFIRM_ERR_CYCLE,
	CONFIRM_ERR_MEMORY,
};

typedef void (*confirm_fn)(bool confirmed, void *arg);

struct confirm_info {
	uint8_t type;			// pending request; CONFIRM_NONE if none
	uint16_t remaining_s;
	char detail[CONFIRM_DETAIL_MAX];
	uint32_t seq;			// increments with every accepted request
	uint8_t last_type;		// most recently finished request
	uint8_t last_result;
};

int confirm_request(enum confirm_type type, const char *detail, confirm_fn fn, void *arg);
// Device UI: decides the pending request
void confirm_decide(bool confirmed);
void confirm_get(struct confirm_info *c);

const char *confirm_type_str(int type);
const char *confirm_result_str(int result);
const char *confirm_err_str(int err);
