// Application state as seen by the ESP: one snapshot of link, STM32 updater, cassette, network, time and device
// confirmation. Producers keep their own state and call app_changed(); readers take snapshots with app_get() and
// may wait for changes with app_wait().
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cart.h"
#include "commands.h"
#include "confirm.h"
#include "link_master.h"
#include "stm32_update.h"
#include "update.h"

struct app_state {
	uint32_t seq;			// increments with every app_changed()
	struct linkm_snapshot link;
	struct stm32_upd_progress stm32_upd;
	struct update_summary update;	// ESP image
	bool cart_valid;		// cart holds the last successful cassette read
	struct cart_info cart;
	struct cmd_wait wait;		// start held by do not disturb
	bool reservoir;			// SET_RESERVOIR: cart_valid false
	int reservoir_left;		// cycles; negative past the configured count
	uint16_t reservoir_full;	// SET_RESERVOIR_CYCLES
	bool wifi_up;
	uint32_t ip;			// IPv4, network byte order; 0 without connection
	uint8_t wifi_state;		// enum wifi_state
	bool portal;			// setup access point up
	const char *host;		// host name and setup access point SSID
	bool time_valid;
	bool password_set;		// web and API password
	uint8_t fault_acked;		// STM32 fault code acknowledged on the device, 0 none
	struct confirm_info confirm;	// pending device confirmation
	uint8_t pump_warnings;		// bit per dosing pump without coast-down (pumps.h)
	uint32_t pump_warning_seq;
};

void app_init(void);
void app_get(struct app_state *s);
// Waits until the state changed after *seq, at most timeout_ms; updates *seq. False on timeout.
bool app_wait(uint32_t *seq, int timeout_ms);
// Called by producers after their state changed; any task, not from ISRs
void app_changed(void);
// Device fault screen: code acknowledged (0 clears); remote starts are not blocked by it
void app_fault_ack(uint8_t code);
uint8_t app_fault_acked(void);
