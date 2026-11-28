// STM32 control lines (NRST, BOOT0) and UART setup
#pragma once

#include <stdbool.h>
#include <stdint.h>

void stm32_io_init(void);
void stm32_reset(void);
void stm32_boot0(bool high);
// NRST low events, including those from stm32_reset()
uint32_t stm32_nrst_count(void);
uint32_t stm32_nrst_own(void);
