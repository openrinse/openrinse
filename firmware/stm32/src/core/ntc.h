#pragma once

#include <stdint.h>

enum ntc_state {
	NTC_OK,
	NTC_OPEN,
	NTC_SHORT,
	NTC_RANGE,
};

// Water temperature in 0.1 °C from the divider voltage, including the stock offset.
enum ntc_state ntc_convert(uint16_t mv, int16_t *temp_dc);
