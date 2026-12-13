#include "ntc.h"

#include <stddef.h>

// Divider: NTC to 3.3 V, 3.3 kΩ to GND, v measured across 3.3 kΩ resistor.
// R = 3.3 kΩ * (3300 / v - 1), T = 136.0 - 23.9 ln(R / 100 Ω) above
// 2473 Ω, 157.0 - 30.5 ln(R / 100 Ω) below. Table: v for -20..100 °C in 5 °C steps.
// Linear interpolation error < 0.15 K.
#define TABLE_T0_DC		(-200)
#define TABLE_STEP_DC		50

static const uint16_t ntc_mv_table[] = {
	152, 185, 226, 274, 331, 399, 478, 570, 676, 795, 928, 1074, 1230,
	1395, 1566, 1739, 1909, 2039, 2164, 2283, 2394, 2498, 2593, 2680, 2758,
};

#define TABLE_LEN		(sizeof(ntc_mv_table) / sizeof(ntc_mv_table[0]))

// Open input reads near 0 V (pull-down), shorted NTC near 3.3 V
#define MV_OPEN_BELOW		100
#define MV_SHORT_ABOVE		3200
#define TEMP_MIN_DC		(-100)
#define TEMP_MAX_DC		950

enum ntc_state ntc_convert(uint16_t mv, int16_t *temp_dc)
{
	size_t i;
	int32_t t;

	if (mv < MV_OPEN_BELOW)
		return NTC_OPEN;
	if (mv > MV_SHORT_ABOVE)
		return NTC_SHORT;
	if (mv >= ntc_mv_table[TABLE_LEN - 1])
		return NTC_RANGE;

	for (i = 1; mv >= ntc_mv_table[i]; i++)
		;
	t = TABLE_T0_DC + (int32_t)(i - 1) * TABLE_STEP_DC +
	    (int32_t)(mv - ntc_mv_table[i - 1]) * TABLE_STEP_DC / (ntc_mv_table[i] - ntc_mv_table[i - 1]);
	*temp_dc = (int16_t)t;
	if (t < TEMP_MIN_DC || t > TEMP_MAX_DC)
		return NTC_RANGE;
	return NTC_OK;
}
