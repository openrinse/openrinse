// Development tools, CONFIG_OPENRINSE_DEVTOOLS: debug text bridge, STM32 image upload, raw flash write
#pragma once

#include <stdbool.h>

#define DEVTOOLS_HELP		"dbg | stm32 run | stm32 stall | cart force prime|purge|both|none"

void devtools_start(void);
void devtools_http_register(void);
// Control port command; false if not a devtools command
bool devtools_cmd(int argc, char **argv, void (*out)(const char *fmt, ...));
