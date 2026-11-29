// System state kept by main.c
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SYS_RESET_HIST_LEN	8

bool sys_safe_mode(void);
uint32_t sys_crash_boots(void);
void sys_reset_history(uint8_t out[SYS_RESET_HIST_LEN]);
// OTA image state: "valid", "pending" (rollback armed) or "undefined" (serial install)
const char *sys_ota_state(void);
// Unused stack in bytes per known task; tasks not running are left out
void sys_stacks(void (*fn)(const char *name, unsigned free_b, void *arg), void *arg);
