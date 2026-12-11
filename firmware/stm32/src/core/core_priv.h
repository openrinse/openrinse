// Shared state of the core modules.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "link_msg.h"
#include "ntc.h"
#include "version.h"

#define BIT(o)			(1u << (o))

// Inputs after debouncing (tank_full: latched), sampled once per core_poll()
struct sense {
	uint32_t now;
	bool door_open;		// raw open, or closed for less than the close debounce time
	bool tank_full;		// float up at boot or at any time since the fill pump last took water
	uint8_t aux;
	bool aux_fault;
	bool uv_detect_low;
	uint16_t ntc_mv;
	enum ntc_state ntc;
	int16_t temp_dc;	// valid if ntc == NTC_OK
};

extern struct sense sense;

// Logs the fault, latches it as active fault and lets the cycle engine react.
void fault_raise(uint8_t code, uint16_t a, uint16_t b);
void fault_clear(void);

void core_status(struct link_status *st);
void core_info(struct link_info *info);
uint8_t core_led(const struct link_led *led);

enum core_module {
	MOD_INPUTS,
	MOD_LINK,
	MOD_CYCLE,
	MOD_SAFETY,
	MOD_COUNT
};

#ifdef CORE_TEST
struct core_inject {
	uint8_t stall_mask;		// bit = enum core_module: poll skipped
	bool phase_clock_stall;		// cycle engine phase time does not advance
	bool ignore_phase_end;		// cycle engine ignores a forced phase end
};

extern struct core_inject core_inject;
#define INJECTED(x)		(core_inject.x)
#else
#define INJECTED(x)		0
#endif
