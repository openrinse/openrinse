// Command layer: the single entry for machine commands from the device UI, control port, web UI and MQTT.
// Permission rules are applied here; commands run one at a time in the commands task (link transactions, cassette
// EEPROM access, recipe upload).
//
// Rules:
// - CMD_START from a network source only with SET_REMOTE_START on.
// - All commands except CMD_CART_READ refused while the STM32 is being updated.
// - All commands except CMD_CART_READ, CMD_STM32_UPDATE and CMD_REBOOT refused while the STM32 is incompatible.
// - CMD_STM32_UPDATE and CMD_REBOOT refused while a cycle runs; CMD_REBOOT also during an STM32 update.
// - Pause, resume, cancel, door release, drain and LED are allowed from every source.
// - CMD_AUTH_RESET from the device only, in every state.
// - CMD_FW_SWITCH from the device only, as CMD_REBOOT otherwise.
// - ESP updates and SETTING_CONFIRM settings from network sources need a device confirmation (update.c, settings.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cart.h"
#include "cycles.h"
#include "link_msg.h"

// Stored in the event log: append only
enum cmd_src {
	CMD_SRC_DEVICE,
	CMD_SRC_CONTROL,		// TCP control port
	CMD_SRC_WEB,
	CMD_SRC_MQTT,
};

#define CMD_SRC_REMOTE(src)	((src) != CMD_SRC_DEVICE)

enum cmd_type {
	CMD_START,
	CMD_PAUSE,
	CMD_RESUME,
	CMD_CANCEL,
	CMD_DOOR_RELEASE,		// 600 ms pulse (stock)
	CMD_DRAIN,			// built-in drain recipe, offered after an interrupted cycle
	CMD_CART_READ,
	CMD_CART_REWIND,
	CMD_LED,
	CMD_STM32_UPDATE,		// embedded image
	CMD_REBOOT,			// ESP restart
	CMD_AUTH_RESET,			// web password deleted (NVS write in the commands task)
	CMD_FW_SWITCH,			// ESP restart with the image in the other OTA slot
	CMD_COUNT
};

#define CMD_FILL_SETTING	0xff	// CMD_START: fill mode from SET_FILL

struct cmd_req {
	uint8_t type;			// enum cmd_type
	union {
		struct {
			struct cycle_sel sel;
			uint8_t fill;	// LINK_FILL_NV, LINK_FILL_YV or CMD_FILL_SETTING
		} start;
		struct link_led led;
	};
};

enum cmd_res {
	CMD_OK = 0,
	CMD_ERR_REMOTE_START,		// network start with SET_REMOTE_START off
	CMD_ERR_BUSY,			// queue full
	CMD_ERR_STATE,			// not allowed in the current state (see rules)
	CMD_ERR_PARAM,
	CMD_ERR_INCOMPATIBLE,		// STM32 protocol differs
	CMD_ERR_LINK,			// STM32 refused or did not reply; detail in link_res
	CMD_ERR_CART,			// cassette access failed; detail in cart_res
	CMD_ERR_UPDATE,			// STM32 updater or ESP image switch refused; detail in upd_err
	CMD_ERR_TIMEOUT,		// cmd_run: no result within the caller's timeout
	CMD_ERR_SOURCE,			// not allowed from this source
};

struct cmd_done {
	uint32_t ticket;
	uint8_t type;
	uint8_t src;
	uint8_t res;			// enum cmd_res
	int8_t link_res;		// enum link_result or LINKM_ERR_*
	uint8_t cart_res;		// enum cart_res
	uint8_t upd_err;		// enum stm32_upd_err, CMD_FW_SWITCH: enum update_err
	struct cart_start start;	// CMD_START
	struct cart_info ci;		// CMD_CART_READ, CMD_CART_REWIND
};

void cmd_init(void);

// Checks the rules and queues the command; does not block. Returns CMD_OK and the ticket, or the refusal. The
// result is reported through cmd_last().
int cmd_submit(const struct cmd_req *rq, enum cmd_src src, uint32_t *ticket);

// Submits and waits for the result (network tasks only)
int cmd_run(const struct cmd_req *rq, enum cmd_src src, int timeout_ms, struct cmd_done *out);

// Last completed command of any source; ticket 0 before the first
void cmd_last(struct cmd_done *d);
// Last completed command of one source: not replaced by commands of other sources
void cmd_last_src(enum cmd_src src, struct cmd_done *d);
// A command is queued or executing
bool cmd_busy(void);

// ok, result, link and cassette fields of a command result (HTTP API, MQTT)
struct cJSON;
void cmd_result_json(struct cJSON *j, int res, const struct cmd_done *d);
const char *cmd_res_str(int res);
const char *cmd_type_str(int type);
