// Link master: polls the STM32, executes commands, supervises the link
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link_msg.h"

#define LINKM_ERR_NO_REPLY	(-1)
#define LINKM_ERR_BUSY		(-2)	// queue full or link suspended
#define LINKM_ERR_TIMEOUT	(-3)	// caller timeout
#define LINKM_ERR_BAD_REPLY	(-4)
#define LINKM_ERR_INCOMPATIBLE	(-5)	// STM32 reports another LINK_PROTO

struct linkm_stats {
	uint32_t requests;
	uint32_t retries;
	uint32_t no_reply;
	uint32_t rx_errors;
	uint32_t losses;
	uint32_t stm32_resets;
};

struct linkm_snapshot {
	bool up;
	bool ever_up;
	bool suspended;
	bool status_valid;
	bool info_valid;
	bool incompatible;		// info.proto != LINK_PROTO: only INFO and the state are polled, commands refused
	bool power_lost;		// a cycle ran at the last power loss (STM32 idle without INTERRUPTED)
	bool cycle_possible;		// last STATUS showed a cycle; before the first STATUS: NVS, unless power-on reset
	uint8_t incompatible_state;	// STATUS state byte of an incompatible STM32, 0xff unknown
	struct link_status st;
	struct link_info info;
	uint32_t down_ms;		// time since the last valid reply
	uint32_t cycle_ends;		// CYCLE_END entries seen since boot
	uint16_t end_reason;
	uint16_t end_active_s;
	uint8_t cmd_type;		// last command and its result
	int8_t cmd_result;
	uint32_t cmd_count;
	uint32_t starts;		// accepted START commands
	struct linkm_stats stats;
};

// No NRST and no STM32 update while the link is down for less than this after a cycle was seen
#define LINKM_CYCLE_HOLD_MS	((LINK_CYCLE_MAX_S + 600u) * 1000u)

void linkm_start(void);
void linkm_get(struct linkm_snapshot *s);
// Last STATUS shows a cycle (state other than IDLE)
static inline bool linkm_snap_running(const struct linkm_snapshot *s)
{
	return s->status_valid && s->st.state != LINK_ST_IDLE;
}
bool linkm_cycle_running(void);
// The power-loss notice is acknowledged (or a drain started)
void linkm_power_lost_clear(void);

// Returns the result code (enum link_result) or LINKM_ERR_*
int linkm_command(uint8_t type, const uint8_t *payload, uint8_t len, int timeout_ms);

// Cartridge EEPROM access, split into CART_READ chunks and CART_WRITE pages. Blocking, timeout per message.
// Result as linkm_command; LINK_RES_HW_ERROR without cartridge, LINK_RES_BAD_STATE outside idle.
int linkm_cart_read(uint8_t addr, uint8_t *buf, size_t len, int timeout_ms);
int linkm_cart_write(uint8_t addr, const uint8_t *buf, size_t len, int timeout_ms);

// Stops link traffic for the STM32 updater; false if the link task did not stop in time
bool linkm_suspend(int timeout_ms);
void linkm_resume(void);

const char *linkm_result_str(int res);
