#include "strings.h"

static const char *const table[S_COUNT] = {
	[S_NONE]				= "",

	[S_SET_FILL]				= "Fill",
	[S_SET_FILL_HINT]			= "Manual: tank filled by hand. Supply: inlet valve",
	[S_SET_REMOTE_START]			= "Remote start",
	[S_SET_REMOTE_START_HINT]		= "Network may start cycles",
	[S_SET_DOSE_WITHOUT_CASSETTE]		= "Dose without cassette",
	[S_SET_DOSE_WITHOUT_CASSETTE_HINT]	= "Dose from external tanks when no cassette is inserted",
	[S_SET_STANDBY]				= "Display standby",
	[S_SET_STANDBY_HINT]			= "Seconds without input, 0: never",
	[S_SET_HIDDEN_CYCLES]			= "Cycles",
	[S_SET_TZ]				= "Time zone",
	[S_SET_TZ_HINT]				= "POSIX TZ. Example: CET-1CEST,M3.5.0,M10.5.0/3",
	[S_SET_NTP]				= "NTP server",
	[S_SET_NTP_HINT]			= "Empty: server from DHCP. Example: time.cloudflare.com",
};

const char *str(enum str_id id)
{
	return (unsigned)id < S_COUNT && table[id] ? table[id] : "";
}
