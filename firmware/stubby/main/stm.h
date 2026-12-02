// STM32 control lines (BOOT0, NRST) and bootloader UART
#pragma once

#include <stdbool.h>
#include <stdint.h>

void stm_init(void);
// BOOT0 low, NRST pulse: the STM32 starts its application
void stm_run(void);
// NRST low events, including own pulses and STM32 internal resets
uint32_t stm_nrst_count(void);
bool stm_nrst_high(void);
