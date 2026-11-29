// User-facing texts of the device UI and of setting labels and hints, in one table (strings.c). Prepares
// translations: callers use ids, never literals. Control port and log texts are not included.
#pragma once

enum str_id {
	S_NONE,

	// setting labels and hints
	S_SET_FILL,
	S_SET_FILL_HINT,
	S_SET_REMOTE_START,
	S_SET_REMOTE_START_HINT,
	S_SET_DOSE_WITHOUT_CASSETTE,
	S_SET_DOSE_WITHOUT_CASSETTE_HINT,
	S_SET_STANDBY,
	S_SET_STANDBY_HINT,
	S_SET_HIDDEN_CYCLES,
	S_SET_TZ,
	S_SET_TZ_HINT,
	S_SET_NTP,
	S_SET_NTP_HINT,			// "Empty: server from DHCP. Example: time.cloudflare.com"

	// device UI texts: added by the UI workstream

	S_COUNT
};

const char *str(enum str_id id);
