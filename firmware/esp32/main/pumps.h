// Dosing pump check: coast-down measurements after doses (STM32 LINK_EV_DOSE_COAST). A pump whose latest complete
// measurement has no sense edge later than 1 ms after switch-off is reported as disconnected or seized (warning,
// setting SET_PUMP_CHECK). Thread-safe.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "link_msg.h"

#define PUMPS			2	// detergent, rinse aid
#define PUMP_HISTORY		8

struct pump_meas {
	uint32_t unix;			// 0: wall time unknown when measured
	uint16_t edges;
	uint16_t last_01ms;		// last edge [0.1 ms], 0 none
	bool incomplete;
};

struct pump_info {
	uint8_t n;			// measurements, newest last
	struct pump_meas m[PUMP_HISTORY];
	bool warning;
};

// Rebuilds the history from the event log; after evlog_init() and settings_init()
void pumps_init(void);
// Link task: STM32 log entry as it is stored
void pumps_on_log(const struct link_log_entry *e);
void pumps_get(unsigned pump, struct pump_info *out);
// Bit per pump with a warning (SET_PUMP_CHECK on)
uint8_t pumps_warnings(void);
// Increments when a pump gets a new warning
uint32_t pumps_warning_seq(void);
