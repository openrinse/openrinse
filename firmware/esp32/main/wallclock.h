// Wall time from SNTP. Valid after the first synchronisation since boot; invalid time is not shown.
#pragma once

#include <stdbool.h>
#include <time.h>

#define WALLCLOCK_TZ_MAX	63

// After esp_netif_init()
void wallclock_start(void);
bool wallclock_valid(void);
// Local time of t; false while the time is not valid
bool wallclock_local(time_t t, struct tm *tm);
// POSIX TZ string, e.g. "CET-1CEST,M3.5.0,M10.5.0/3"; false if malformed
bool wallclock_tz_valid(const char *tz);
void wallclock_tz_apply(const char *tz);
