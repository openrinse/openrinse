// Safety supervisor (docs/firmware-design.md 4.3): filters the desired outputs of the cycle engine and is the
// only caller of hw_outputs_apply().
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cycle.h"

void safety_init(void);
void safety_cycle_start(void);
void safety_poll(const struct cycle_req *rq);
uint16_t safety_applied(void);
bool safety_heater_locked(void);
