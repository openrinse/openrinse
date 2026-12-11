// Wall time from SNTP. Valid after the first synchronisation since boot; invalid time is not shown.
#pragma once

#include <stdbool.h>
#include <time.h>

// After esp_netif_init(), before the station connects. NTP server from setting SET_NTP, or from DHCP
// (option 42) if the setting is empty; no fallback server, applied at the next boot. SET_TZ changes apply at once.
void wallclock_init(void);
// Station got an IP address
void wallclock_net_up(void);
// Host name or address characters, empty allowed
bool wallclock_server_valid(const char *s);
bool wallclock_valid(void);
// Local time of t; false while the time is not valid
bool wallclock_local(time_t t, struct tm *tm);

// Finish time with remaining_s left, to the nearest minute: device, web UI and MQTT show the same
static inline time_t wallclock_finish(unsigned remaining_s)
{
	return (time(NULL) + remaining_s + 30) / 60 * 60;
}
// End of the do-not-disturb time (SET_DND) the local time is in; 0: not in one, or time not valid
time_t wallclock_dnd_end(void);
// POSIX TZ string, e.g. "CET-1CEST,M3.5.0,M10.5.0/3"; false if malformed
bool wallclock_tz_valid(const char *tz);
