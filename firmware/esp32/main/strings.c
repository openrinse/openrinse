#include <stddef.h>
#include <stdint.h>

#include "link_msg.h"
#include "strings.h"

static const char *const table[S_COUNT] = {
	[S_NONE]				= "",

	[S_SET_FILL]				= "Fill",
	[S_SET_FILL_HINT]			= "Manual: tank filled by hand. Fixed supply: inlet valve",
	[S_SET_REMOTE_START]			= "Remote start",
	[S_SET_REMOTE_START_HINT]		= "Network may start cycles",
	[S_SET_DOSE_WITHOUT_CASSETTE]		= "Dose without cassette",
	[S_SET_DOSE_WITHOUT_CASSETTE_HINT]	= "For use with external reservoir mods",
	[S_SET_STANDBY]				= "Display standby",
	[S_SET_STANDBY_HINT]			= "Seconds without input, 0: never",
	[S_SET_HIDDEN_CYCLES]			= "Cycles",
	[S_SET_TZ]				= "Time zone",
	[S_SET_TZ_HINT]				= "POSIX TZ. Example: CET-1CEST,M3.5.0,M10.5.0/3",
	[S_SET_NTP]				= "NTP server",
	[S_SET_NTP_HINT]			= "Empty: server from DHCP. Example: time.cloudflare.com",
	[S_SET_MQTT_URI]			= "MQTT broker",
	[S_SET_MQTT_URI_HINT]			= "Empty: MQTT off. Example: mqtt://192.168.1.10:1883",
	[S_SET_MQTT_USER]			= "MQTT user",
	[S_SET_MQTT_PASS]			= "MQTT password",
	[S_SET_MQTT_PREFIX]			= "MQTT discovery prefix",
	[S_SET_MQTT_PREFIX_HINT]		= "Home Assistant default: homeassistant",
	[S_SET_UPDATE_CONFIRM]			= "Update confirmation",
	[S_SET_UPDATE_CONFIRM_HINT]		= "You can turn confirmation off in settings.",
	[S_SET_UPDATE_CHECK]			= "Update check",
	[S_SET_UPDATE_CHECK_HINT]		= "Every 24 h, notification only",
	[S_SET_UPDATE_REPO]			= "Update repository",
	[S_SET_UPDATE_REPO_HINT]		= "GitHub owner/repository. Empty: none",
	[S_SET_UPDATE_URL]			= "Update manifest URL",
	[S_SET_UPDATE_URL_HINT]			= "Overrides the repository. Example: http://192.168.1.10:8000/openrinse-manifest.json",

	[S_BACK]				= "Back",
	[S_START]				= "Start",
	[S_BUSY]				= "Busy, try again",
	[S_REFUSED]				= "Refused: %s",
	[S_NOT_STARTED]				= "Not started: %s",
	[S_UPDATE_REFUSED]			= "Update: %s",
	[S_SETTING_NOT_STORED]			= "Setting not stored",
	[S_LABEL_VALUE]				= "%s: %s",
	[S_DOOR_OPEN]				= "Door open",

	[S_HINT_IDLE_START]			= "OK: start   < >: select",
	[S_HINT_IDLE_OPEN]			= "OK: open   < >: select",
	[S_HINT_SELECT]				= "< >: select",
	[S_HINT_SELECT_BACK]			= "< >: select   OK: back",
	[S_HINT_SELECT_OPEN]			= "< >: select   OK: open",
	[S_HINT_SELECT_START]			= "< >: select   OK: start",
	[S_HINT_SELECT_CHANGE]			= "< >: select   OK: change",
	[S_HINT_SELECT_CONFIRM]			= "< >: select   OK: confirm",
	[S_HINT_CANCEL_CONFIRM]			= "< >: cancel   OK: confirm",
	[S_HINT_CANCEL_START]			= "< >: cancel   OK: start",
	[S_HINT_CANCEL]				= "OK: cancel",
	[S_CONFIRM_LOCAL]			= "Press OK on the device",
	[S_HINT_PAUSE]				= "OK: pause",
	[S_HINT_DRAIN]				= "OK: drain",
	[S_HINT_ACK]				= "OK: acknowledge",
	[S_HINT_CONTINUE]			= "OK: continue",
	[S_HINT_UPDATE]				= "OK: update",
	[S_HINT_DISMISS]			= "OK: dismiss",
	[S_HINT_NO_SWITCH_OFF]			= "Do not switch off",
	[S_HINT_REJECT_CONFIRM]			= "OK: confirm   < >: reject",

	[S_DURATION_H]				= "%u:%02u h",
	[S_DURATION_MIN]			= "%u min",
	[S_READY_AT]				= "Finishes %02d:%02d",
	[S_CUSTOM_TITLE]			= "Custom %u min %u \xc2\xb0" "C",
	[S_SUMMARY_HEAT]			= "About %s, up to %u \xc2\xb0" "C",
	[S_SUMMARY_NO_HEAT]			= "About %s, no heating",

	[S_IDLE_START]				= "Start %s",
	[S_CHOOSE_CYCLE]			= "Choose cycle",
	[S_CASSETTE]				= "Cassette",
	[S_SETTINGS]				= "Settings",
	[S_CUSTOM_CHOOSE]			= "Choose time and temperature",
	[S_CUSTOM]				= "Custom",
	[S_CUSTOM_TIME]				= "Time: %u min",
	[S_CUSTOM_TEMP]				= "Temperature: %u \xc2\xb0" "C",

	[S_FILL_MANUAL]				= "Manual",
	[S_FILL_SUPPLY]				= "Fixed supply",
	[S_FILL_MANUAL_DETAIL]			= "Tank filled via top port",
	[S_FILL_SUPPLY_DETAIL]			= "Tank filled via inlet valve",
	[S_DOSE_DETAIL]				= "For external reservoir mods",
	[S_CYCLES_SHOWN]			= "%u of %u shown",
	[S_CYCLE_SHOWN]				= "shown",
	[S_CYCLE_HIDDEN]			= "hidden",
	[S_ONE_CYCLE_VISIBLE]			= "You can't hide all cycles",
	[S_NETWORK]				= "Network",
	[S_CONNECTED]				= "connected",
	[S_NOT_CONNECTED]			= "not connected",
	[S_NETWORK_DETAIL]			= "%s   IP %s",
	[S_PASSWORD_SET]			= "Password set",
	[S_NO_PASSWORD]				= "No password",
	[S_PASSWORD_RESET_ITEM]			= "Reset password",
	[S_PASSWORD_RESET_CONFIRM]		= "Delete password? OK to confirm",
	[S_PASSWORD_RESET_DONE]			= "Password deleted",
	[S_NOT_SET_UP]				= "not set up",
	[S_SETUP_MODE]				= "setup mode",
	[S_WIFI]				= "Wi-Fi",
	[S_WIFI_SETUP]				= "Wi-Fi setup",
	[S_WIFI_SETUP_START]			= "Starts access point %s",
	[S_WIFI_SETUP_CONFIRM]			= "Start Wi-Fi setup? OK to confirm",
	[S_WIFI_SETUP_ACTIVE]			= "Wi-Fi setup active",
	[S_WIFI_SETUP_JOIN]			= "Join Wi-Fi %s",
	[S_WIFI_SETUP_OPEN]			= "Open %s",
	[S_IDLE_WIFI_SETUP]			= "Wi-Fi setup: %s",

	[S_CART_READING]			= "Reading",
	[S_CART_NOT_READ]			= "Not read",
	[S_CART_NONE]				= "No cassette",
	[S_CART_COUNT_FULL]			= "%s %u/%u",
	[S_CART_COUNT]				= "%s %u",
	[S_CART_UNKNOWN]			= "Unknown",
	[S_CART_UNKNOWN_TYPE]			= "Unknown cassette type",
	[S_CART_REWIND_CONFIRM]			= "Rewind to %u? OK to confirm",
	[S_CART_SEL_REWIND]			= "[Rewind]   Back",
	[S_CART_SEL_BACK]			= " Rewind   [Back]",
	[S_CART_RESET]				= "Cassette reset",
	[S_CART_EMPTY]				= "Cassette empty",
	[S_CART_CHANGED]			= "Cassette changed",
	[S_CART_INSERT]				= "Insert a new cassette or start",
	[S_START_ANYWAY]			= "Start %s?",
	[S_CART_ABSENT]				= "No cassette: no dosing",
	[S_CART_PRIME]				= "New cassette: priming",
	[S_CART_PURGE]				= "Last cassette wash: purging",

	[S_PREFILL]				= "Filling tank",
	[S_CANCELLING]				= "Cancelling: draining",
	[S_PH_DRAIN]				= "Draining",
	[S_PH_FILL]				= "Filling",
	[S_PH_WASH]				= "Washing",
	[S_PH_RINSE]				= "Rinsing",
	[S_PH_DRY]				= "Drying",
	[S_PH_WAIT]				= "Waiting",
	[S_PH_UNKNOWN]				= "?",
	[S_RUN_LEFT]				= "%s   %s left",
	[S_RUN_WATER_SETPOINT]			= "%s / %u \xc2\xb0" "C%s",
	[S_RUN_WATER]				= "%s \xc2\xb0" "C%s",
	[S_RUN_NO_DOSING]			= "   No dosing",
	[S_PAUSED]				= "Paused",
	[S_PAUSE_WATER]				= "Tank not full",
	[S_FILL_TANK]				= "Fill the tank to start",
	[S_REMAINING]				= "%s remaining",
	[S_SEL_RESUME]				= "[Resume]   Cancel",
	[S_SEL_CANCEL]				= "  Resume   [Cancel]",

	[S_FAULT_CODE]				= "Fault 0x%02x",
	[S_FAULT_UNKNOWN]			= "Unknown fault",
	[S_FAULT_NTC_OPEN]			= "Temperature sensor open",
	[S_FAULT_NTC_OPEN_ACTION]		= "Check NTC connector",
	[S_FAULT_NTC_SHORT]			= "Temperature sensor short",
	[S_FAULT_NTC_SHORT_ACTION]		= "Check NTC wiring",
	[S_FAULT_NTC_RANGE]			= "Temperature out of range",
	[S_FAULT_NTC_RANGE_ACTION]		= "Check water temperature, check NTC",
	[S_FAULT_OVERTEMP]			= "Water over temperature",
	[S_FAULT_OVERTEMP_ACTION]		= "Check water temperature, check heater relay",
	[S_FAULT_HEAT]				= "Insufficient heat",
	[S_FAULT_HEAT_ACTION]			= "Check heater and heater relay",
	[S_FAULT_PHASE_TIME]			= "Phase time exceeded",
	[S_FAULT_CYCLE_TIME]			= "Cycle time exceeded",
	[S_FAULT_RESTART_ACTION]		= "Restart the cycle",
	[S_FAULT_OUTPUTS]			= "Output safeguard",
	[S_FAULT_OUTPUTS_ACTION]		= "Firmware fault, report the log",
	[S_FAULT_VALVE_TIME]			= "Tank not full after 180 s",
	[S_FAULT_VALVE_TIME_ACTION]		= "Check tap and inlet hose",
	[S_FAULT_AUX_INPUT]			= "Dosing pump feedback",
	[S_FAULT_AUX_INPUT_ACTION]		= "Check dosing pumps",
	[S_FAULT_DOOR_RELEASE]			= "Door release fault",
	[S_FAULT_DOOR_RELEASE_ACTION]		= "Check door actuator",
	[S_FAULT_WATCHDOG]			= "Power board watchdog reset",
	[S_FAULT_WATCHDOG_ACTION]		= "Report the log if repeated",
	[S_FAULT_INTERRUPTED]			= "Cycle interrupted by reset",
	[S_FAULT_INTERRUPTED_ACTION]		= "Run a drain cycle",

	[S_END_DONE]				= "Cycle finished",
	[S_END_CANCELLED]			= "Cycle cancelled",
	[S_END_ABORTED]				= "Cycle fault",
	[S_END_START_FAILED]			= "Tank not filled",
	[S_END_CHECK_SUPPLY]			= "Check the water supply",
	[S_END_OTHER]				= "Cycle ended",
	[S_END_DURATION]			= "Duration %s",

	[S_PB_UPDATE]				= "Power board update",
	[S_PB_PROTO]				= "Firmware protocol %u, required %u",
	[S_PB_IMAGE]				= "Update installs included firmware",
	[S_PB_NO_IMAGE]				= "No power board firmware included",
	[S_CONNECTING]				= "Connecting",
	[S_LINK_FAULT]				= "Link fault",
	[S_LINK_NO_REPLY]			= "No reply from power board for %lu s",
	[S_UPD_FAILED]				= "Failed: %s, %s",
	[S_UPD_PROGRESS]			= "%s %u %%",

	[S_CONFIRM_UPDATE]			= "Install update?",
	[S_CONFIRM_SETTING]			= "Change setting?",
	[S_CONFIRM_STM32_IMAGE]			= "Power board image?",
	[S_CONFIRM_FROM_NETWORK]		= "Requested from network",
	[S_CONFIRM_TIMEOUT]			= "Rejected in %u:%02u min",
	[S_CONFIRM_DONE]			= "Confirmed",
	[S_CONFIRM_REJECTED]			= "Rejected",
	[S_UPDATE_VERSION]			= "Version %s",

	[S_PATTERN]				= "320 x 240\nlines at inset 0..19 px\nred 0, 10   blue 5, 15",
};

const char *str(enum str_id id)
{
	return (unsigned)id < S_COUNT && table[id] ? table[id] : "";
}

struct fault_text {
	uint8_t code;
	enum str_id text;
	enum str_id action;
};

static const struct fault_text faults[] = {
	{ LINK_FAULT_NTC_OPEN,		S_FAULT_NTC_OPEN,	S_FAULT_NTC_OPEN_ACTION },
	{ LINK_FAULT_NTC_SHORT,		S_FAULT_NTC_SHORT,	S_FAULT_NTC_SHORT_ACTION },
	{ LINK_FAULT_NTC_RANGE,		S_FAULT_NTC_RANGE,	S_FAULT_NTC_RANGE_ACTION },
	{ LINK_FAULT_OVERTEMP,		S_FAULT_OVERTEMP,	S_FAULT_OVERTEMP_ACTION },
	{ LINK_FAULT_HEAT_NO_EFFECT,	S_FAULT_HEAT,		S_FAULT_HEAT_ACTION },
	{ LINK_FAULT_PHASE_TIME,	S_FAULT_PHASE_TIME,	S_FAULT_RESTART_ACTION },
	{ LINK_FAULT_CYCLE_TIME,	S_FAULT_CYCLE_TIME,	S_FAULT_RESTART_ACTION },
	{ LINK_FAULT_OUTPUTS,		S_FAULT_OUTPUTS,	S_FAULT_OUTPUTS_ACTION },
	{ LINK_FAULT_VALVE_TIME,	S_FAULT_VALVE_TIME,	S_FAULT_VALVE_TIME_ACTION },
	{ LINK_FAULT_AUX_INPUT,		S_FAULT_AUX_INPUT,	S_FAULT_AUX_INPUT_ACTION },
	{ LINK_FAULT_DOOR_RELEASE,	S_FAULT_DOOR_RELEASE,	S_FAULT_DOOR_RELEASE_ACTION },
	{ LINK_FAULT_WATCHDOG,		S_FAULT_WATCHDOG,	S_FAULT_WATCHDOG_ACTION },
	{ LINK_FAULT_INTERRUPTED,	S_FAULT_INTERRUPTED,	S_FAULT_INTERRUPTED_ACTION },
};

static const struct fault_text *fault_lookup(uint8_t code)
{
	for (size_t i = 0; i < sizeof(faults) / sizeof(faults[0]); i++)
		if (faults[i].code == code)
			return &faults[i];
	return NULL;
}

enum str_id str_fault(uint8_t code)
{
	const struct fault_text *f = fault_lookup(code);

	return f ? f->text : S_FAULT_UNKNOWN;
}

enum str_id str_fault_action(uint8_t code)
{
	const struct fault_text *f = fault_lookup(code);

	return f ? f->action : S_NONE;
}
