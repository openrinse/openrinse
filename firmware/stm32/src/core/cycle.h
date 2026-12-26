// Cycle engine: recipe interpreter, phase timing, thermostat, dosing, pause/resume/cancel, door release and
// service output requests. Produces desired outputs; safety.c decides what is applied.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "link_msg.h"

// Permissions passed to the supervisor with the desired outputs
#define CTX_CYCLE		0x01	// cycle loads permitted
#define CTX_HEAT		0x02	// phase permits heating
#define CTX_VALVE		0x04	// tank fill permitted
#define CTX_SERVICE		0x08	// single service output
#define CTX_DRAIN_DOSE		0x10	// prime or purge: dosing while draining
#define CTX_UV			0x20	// UV lamp permitted

// Outputs stay off after START: users expect a short pause between the key press and the first pump or valve
#define CYCLE_START_DELAY_MS	3000u

struct cycle_req {
	uint16_t outputs;
	uint8_t ctx;
	uint8_t setpoint_c;
	uint8_t phase;
	uint8_t phase_seq;		// changes at every phase entry
	uint32_t phase_nominal_ms;
	bool phase_timing;		// phase time is expected to advance
	bool active;			// cycle time is expected to advance
};

void cycle_init(void);
void cycle_poll(void);
const struct cycle_req *cycle_request(void);

uint8_t cycle_start(const struct link_start *s);
uint8_t cycle_pause(void);
uint8_t cycle_resume(void);
uint8_t cycle_cancel(void);
uint8_t cycle_door_release(uint16_t ms);
uint8_t cycle_service(uint8_t output, uint16_t ms);

// Supervisor: phase overran its time
void cycle_end_phase(void);
void cycle_on_fault(uint8_t code);

void cycle_status(struct link_status *st);
uint8_t cycle_state(void);
