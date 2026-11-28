// Expected stock 4.0.6 recipes in stock phase order: type, T [s], setpoint [°C], detergent, rinse aid [100 ms].
// Transcribed independently of src/core/recipe.c. Departures from stock: ECO/ECO2 BATH_1 split at 2580 s (two
// heat-ups), FRUIT phases with T = 0 left out.
#pragma once

#include "link_msg.h"

struct exp_phase {
	uint8_t type;
	uint16_t time_s;
	uint8_t setpoint_c;
	uint16_t detergent;
	uint16_t rinse;
};

static const struct exp_phase exp_express[] = {
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 30, 0, 0, 0 },
	{ LINK_PH_BATH, 620, 70, 34, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 20, 0, 0, 0 },
	{ LINK_PH_BATH_PULSED, 100, 20, 0, 8 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_FILL, 29, 0, 0, 0 },
	{ LINK_PH_BATH, 240, 65, 0, 0 },
	{ LINK_PH_DRY, 60, 65, 0, 0 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_WAIT, 15, 0, 0, 0 },
	{ LINK_PH_DRAIN, 10, 0, 0, 0 },
	{ LINK_PH_DOOR_DRY, 60, 0, 0, 0 },
};

static const struct exp_phase exp_glass[] = {
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 20, 0, 0, 0 },
	{ LINK_PH_BATH_PULSED, 450, 65, 34, 8 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 29, 0, 0, 0 },
	{ LINK_PH_BATH, 240, 65, 0, 0 },
	{ LINK_PH_DRY, 100, 70, 0, 0 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_WAIT, 15, 0, 0, 0 },
	{ LINK_PH_DRAIN, 10, 0, 0, 0 },
	{ LINK_PH_DOOR_DRY, 60, 0, 0, 0 },
};

static const struct exp_phase exp_daily[] = {
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 29, 0, 0, 0 },
	{ LINK_PH_BATH, 1660, 65, 34, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 25, 0, 0, 0 },
	{ LINK_PH_BATH, 600, 40, 0, 8 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 13, 0, 0, 0 },
	{ LINK_PH_BATH_PULSED, 100, 20, 0, 0 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_FILL, 32, 0, 0, 0 },
	{ LINK_PH_BATH, 300, 65, 0, 0 },
	{ LINK_PH_DRY, 10, 65, 0, 0 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_WAIT, 120, 0, 0, 0 },
	{ LINK_PH_DRAIN, 10, 0, 0, 0 },
	{ LINK_PH_DOOR_DRY, 600, 0, 0, 0 },
};

static const struct exp_phase exp_eco[] = {
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 29, 0, 0, 0 },
	{ LINK_PH_BATH, 2579, 50, 34, 0 },
	{ LINK_PH_BATH, 4200, 50, 0, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 25, 0, 0, 0 },
	{ LINK_PH_BATH, 900, 30, 0, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 13, 0, 0, 0 },
	{ LINK_PH_BATH_PULSED, 600, 30, 0, 8 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 32, 0, 0, 0 },
	{ LINK_PH_BATH, 1700, 30, 0, 0 },
	{ LINK_PH_DRY, 450, 70, 0, 0 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_WAIT, 120, 0, 0, 0 },
	{ LINK_PH_DRAIN, 10, 0, 0, 0 },
	{ LINK_PH_DOOR_DRY, 600, 0, 0, 0 },
};

static const struct exp_phase exp_intensive[] = {
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 29, 0, 0, 0 },
	{ LINK_PH_BATH, 2200, 68, 34, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 25, 0, 0, 0 },
	{ LINK_PH_BATH, 1800, 40, 0, 8 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 13, 0, 0, 0 },
	{ LINK_PH_BATH_PULSED, 100, 20, 0, 0 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_FILL, 32, 0, 0, 0 },
	{ LINK_PH_BATH, 900, 65, 0, 0 },
	{ LINK_PH_DRY, 100, 70, 0, 0 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_WAIT, 120, 0, 0, 0 },
	{ LINK_PH_DRAIN, 10, 0, 0, 0 },
	{ LINK_PH_DOOR_DRY, 0, 0, 0, 0 },
};

static const struct exp_phase exp_maintenance[] = {
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 27, 0, 0, 0 },
	{ LINK_PH_BATH, 900, 65, 0, 500 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 28, 0, 0, 0 },
	{ LINK_PH_BATH, 900, 50, 1400, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 20, 0, 0, 0 },
	{ LINK_PH_BATH_PULSED, 550, 50, 0, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 31, 0, 0, 0 },
	{ LINK_PH_BATH, 700, 65, 0, 0 },
	{ LINK_PH_DRY, 360, 72, 0, 0 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_WAIT, 20, 0, 0, 0 },
	{ LINK_PH_DRAIN, 10, 0, 0, 0 },
	{ LINK_PH_DOOR_DRY, 0, 0, 0, 0 },
};

static const struct exp_phase exp_fruit[] = {
	{ LINK_PH_DRAIN, 40, 0, 0, 0 },
	{ LINK_PH_FILL, 28, 0, 0, 0 },
	{ LINK_PH_BATH, 180, 0, 0, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 29, 0, 0, 0 },
	{ LINK_PH_BATH, 180, 0, 0, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 34, 0, 0, 0 },
	{ LINK_PH_BATH, 180, 0, 0, 0 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_WAIT, 120, 0, 0, 0 },
	{ LINK_PH_DRAIN, 10, 0, 0, 0 },
	{ LINK_PH_DOOR_DRY, 10, 0, 0, 0 },
};

static const struct exp_phase exp_eco2[] = {
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 28, 0, 0, 0 },
	{ LINK_PH_BATH, 2579, 50, 0, 0 },
	{ LINK_PH_BATH, 4200, 50, 0, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 25, 0, 0, 0 },
	{ LINK_PH_BATH, 900, 30, 34, 0 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 15, 0, 0, 0 },
	{ LINK_PH_BATH_PULSED, 600, 30, 0, 8 },
	{ LINK_PH_EMPTY, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 29, 0, 0, 0 },
	{ LINK_PH_BATH, 1700, 30, 0, 0 },
	{ LINK_PH_DRY, 450, 70, 0, 0 },
	{ LINK_PH_EMPTY, 15, 0, 0, 0 },
	{ LINK_PH_WAIT, 120, 0, 0, 0 },
	{ LINK_PH_DRAIN, 10, 0, 0, 0 },
	{ LINK_PH_DOOR_DRY, 600, 0, 0, 0 },
};

static const struct exp_phase exp_flush[] = {
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 33, 0, 0, 0 },
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 35, 0, 0, 0 },
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
	{ LINK_PH_FILL, 56, 0, 0, 0 },
	{ LINK_PH_DRAIN, 15, 0, 0, 0 },
	{ LINK_PH_WAIT, 10, 0, 0, 0 },
	{ LINK_PH_DRAIN, 20, 0, 0, 0 },
};
