#include "ntc.h"

#include <stddef.h>

// Divider: NTC (R25 10 kΩ, B 3950) to 3.3 V, 3.3 kΩ to GND, v measured across the 3.3 kΩ resistor.
// Table: v = 3300 * 3300 / (R + 3300) for -20..100 °C in 5 °C steps, R from the B equation.
// Linear interpolation error < 0.15 K.
#define TABLE_T0_DC		(-200)
#define TABLE_STEP_DC		50

static const uint16_t ntc_mv_table[] = {
	100, 134, 177, 230, 295, 373, 464, 569, 688, 819, 961, 1111, 1266,
	1424, 1581, 1735, 1882, 2022, 2152, 2273, 2383, 2483, 2572, 2653, 2724,
};

#define TABLE_LEN		(sizeof(ntc_mv_table) / sizeof(ntc_mv_table[0]))

// Stock firmware adds 1.0 °C to the computed temperature; kept so that setpoints behave as stock.
#define STOCK_OFFSET_DC		10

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
	t += STOCK_OFFSET_DC;
	*temp_dc = (int16_t)t;
	if (t < TEMP_MIN_DC || t > TEMP_MAX_DC)
		return NTC_RANGE;
	return NTC_OK;
}
