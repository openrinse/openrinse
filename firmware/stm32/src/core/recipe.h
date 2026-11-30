// Recipes: built-in stock cycles and drain, uploaded recipes, validation against fixed limits.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "link_msg.h"

#define RECIPE_MAX_PHASES	24

// Phase timing as stock 4.0.6 (docs/firmware-design.md 4.4)
#define FILL_DELAY_MS		5000u
// Fill pump time that counts as water in the tub for heating. Shortest stock fill before a heated bath is 13 s
// (BATH_3 fill in DLY, INTS, ECO and 4-bath custom recipes, firmware 4.0.6); 10 % margin against pump tolerance.
#define WATER_FILL_MIN_MS	11700u
#define EMPTY_WASH_MS		5000u
#define PULSE_ON_MS		4000u
#define PULSE_PERIOD_MS		6000u
#define DRY_VALVE_MS		180000u		// YV refill; stock 100 s
#define DOOR_DRY_PULSE_MS	1000u

#define RINSE_LATE_MS		(LINK_RINSE_LATE_S * 1000u)
#define DRAIN_DOSE_RUNOUT_MS	1000u		// drain after a prime or purge dose

struct phase {
	uint16_t time_s;
	uint16_t detergent;	// 100 ms
	uint16_t rinse;		// 100 ms
	uint8_t type;
	uint8_t setpoint_c;
	uint8_t flags;		// LINK_PHF_*
};

// NULL for an unknown id
const struct phase *recipe_builtin(uint8_t id, uint8_t *count);

// Returns LINK_RES_OK or LINK_RES_RECIPE_INVALID; *bad = index of the first rejected phase.
uint8_t recipe_validate(const struct phase *ph, uint8_t n, uint8_t *bad);

// drain_dose: the phase runs its prime or purge doses, which may extend it
uint32_t recipe_phase_ms(const struct phase *p, bool drain_dose);
// Dose of one pump in phase p [ms]. Bath doses scaled by pct (START), at most 150 s and the phase time after the
// dose start; prime and purge doses unscaled
uint32_t recipe_dose_ms(const struct phase *p, bool rinse, uint16_t pct);
// Worst case: all prime and purge doses run
uint32_t recipe_total_s(const struct phase *ph, uint8_t n);
// A BATH, BATH_PULSED or DRY phase needs a full tank at start; FILL without one may run dry (flush).
bool recipe_needs_water(const struct phase *ph, uint8_t n);

// Upload buffer; index 0 starts a new upload.
uint8_t recipe_upload(const struct link_recipe *r);
// NULL unless exactly n phases were uploaded and their CRC matches.
const struct phase *recipe_uploaded(uint8_t n, uint16_t crc);
