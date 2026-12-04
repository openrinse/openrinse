#include <stddef.h>
#include <stdint.h>

#include "link_msg.h"
#include "strings.h"

static const char *const table[S_COUNT] = {
	[S_NONE]				= "",

	[S_GRP_MACHINE]				= "Machine",
	[S_GRP_DOSING]				= "Dosing",
	[S_GRP_DISPLAY]				= "Display and sound",
	[S_GRP_LIGHT]				= "Interior light",
	[S_GRP_TIME]				= "Time",
	[S_GRP_UPDATE]				= "Updates",
	[S_GRP_MQTT]				= "Home Assistant (MQTT)",
	[S_SET_FILL]				= "Fill",
	[S_SET_FILL_HINT]			= "Manual: tank filled by hand. Fixed supply: inlet valve",
	[S_SET_REMOTE_START]			= "Remote start",
	[S_SET_REMOTE_START_HINT]		= "Network may start cycles",
	[S_SET_DOSE_WITHOUT_CASSETTE]		= "External reservoir",
	[S_SET_DOSE_WITHOUT_CASSETTE_HINT]	= "Dosing pumps run without a cassette inserted",
	[S_SET_DOSE_DETERGENT]			= "Detergent dose",
	[S_SET_DOSE_RINSE]			= "Rinse aid dose",
	[S_SET_PUMP_CHECK]			= "Pump check",
	[S_SET_PUMP_CHECK_HINT]			= "Warning when a dosing pump does not coast down after a dose (disconnected or seized)",
	[S_SET_DOSE_PCT_HINT]			= "% of the recipe dose, 0: off. Not applied to Maintenance",
	[S_SET_STANDBY]				= "Display standby",
	[S_SET_STANDBY_HINT]			= "Seconds without input, 0: never",
	[S_SET_HIDDEN_CYCLES]			= "Cycles",
	[S_SET_KEY_SOUND]			= "Key sound",
	[S_SET_KEY_SOUND_HINT]			= "Click on key press",
	[S_SET_START_MELODY]			= "Start melody",
	[S_SET_FINISH_MELODY]			= "Finish melody",
	[S_SET_FAULT_MELODY]			= "Fault melody",
	[S_SET_ATTENTION_MELODY]		= "Attention melody",
	[S_SET_MELODY_HINT]			= "RTTTL. Empty: built-in, off: none",
	[S_SET_LED_MODE]			= "Mode",
	[S_SET_LED_MODE_HINT]			= "Machine state: white idle, cyan running, yellow paused. Red on a fault in all modes",
	[S_SET_LED_COLOUR]			= "Colour",
	[S_SET_LED_COLOUR_HINT]			= "Static colour mode",
	[S_LED_OFF]				= "Off",
	[S_LED_STATIC]				= "Static colour",
	[S_LED_STATE]				= "Machine state",
	[S_LED_GAMING]				= "Gaming",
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
	[S_SET_UPDATE_CONFIRM_HINT]		= "Require physical confirmation for firmware updates",
	[S_SET_UPDATE_CHECK]			= "Update check",
	[S_SET_UPDATE_CHECK_HINT]		= "Every 24 h, notification only",
	[S_SET_UPDATE_REPO]			= "Update repository",
	[S_SET_UPDATE_REPO_HINT]		= "GitHub owner/repository. Empty: none",
	[S_SET_UPDATE_URL]			= "Update manifest URL",
	[S_SET_UPDATE_URL_HINT]			= "Overrides the repository. Example: http://192.168.1.10:8000/openrinse-manifest.json",

	[S_OFF]					= "Off",
	[S_ON]					= "On",
	[S_BACK]				= "Back",
	[S_START]				= "Start",
	[S_BUSY]				= "Busy, try again",
	[S_REFUSED]				= "Refused: %s",
	[S_NOT_STARTED]				= "Not started: %s",
	[S_UPDATE_REFUSED]			= "Update: %s",
	[S_SETTING_NOT_STORED]			= "Setting not stored",
	[S_DOOR_OPEN]				= "Door open",
	[S_PUMP_DET]				= "Detergent pump",
	[S_PUMP_RINSE]				= "Rinse aid pump",
	[S_PUMP_BOTH]				= "Dosing pumps",
	[S_PUMP_NO_COAST]			= "Disconnected or seized",
	[S_PUMP_NO_COAST_DETAIL]		= "Check the pump connection",

	[S_ACT_START]				= "Start",
	[S_ACT_OPEN]				= "Open",
	[S_ACT_CHANGE]				= "Change",
	[S_ACT_CONFIRM]				= "Confirm",
	[S_ACT_CANCEL]				= "Cancel",
	[S_ACT_PAUSE]				= "Pause",
	[S_ACT_RESUME]				= "Resume",
	[S_ACT_DRAIN]				= "Drain",
	[S_ACT_OK]				= "OK",
	[S_ACT_CONTINUE]			= "Continue",
	[S_ACT_UPDATE]				= "Update",
	[S_ACT_REJECT]				= "Reject",
	[S_ACT_DELETE]				= "Delete",
	[S_ACT_CANCEL_CYCLE]			= "Cancel cycle",
	[S_ACT_REWIND]				= "Rewind",
	[S_TEMP_C]				= "%u \xc2\xb0" "C",
	[S_NO_HEATING]				= "No heating",
	[S_IDLE_RECENT]				= "Last used",
	[S_CONFIRM_LOCAL]			= "Press OK on the device",
	[S_HINT_NO_SWITCH_OFF]			= "Do not switch off",

	[S_DURATION_H]				= "%u:%02u h",
	[S_DURATION_MIN]			= "%u min",
	[S_CUSTOM_TITLE]			= "Custom %u min %u \xc2\xb0" "C",

	[S_CASSETTE]				= "Cassette",
	[S_SETTINGS]				= "Settings",
	[S_CUSTOM]				= "Custom",
	[S_CUSTOM_TIME]				= "Time: %u min",
	[S_CUSTOM_TEMP]				= "Temperature: %u \xc2\xb0" "C",

	[S_FILL_MANUAL]				= "Manual",
	[S_FILL_SUPPLY]				= "Fixed supply",
	[S_FILL_MANUAL_DETAIL]			= "Tank filled via top port",
	[S_FILL_SUPPLY_DETAIL]			= "Tank filled via inlet valve",
	[S_DOSE_DETAIL]				= "Dosing without cassette",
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
	[S_PASSWORD_RESET_CONFIRM]		= "Delete password?",
	[S_PASSWORD_RESET_DONE]			= "Password deleted",
	[S_FIRMWARE]				= "Rollback",
	[S_FIRMWARE_RUNNING]			= "This slot: %s",
	[S_FIRMWARE_OTHER]			= "Other slot: %s",
	[S_FIRMWARE_NO_OTHER]			= "Other slot empty",
	[S_FIRMWARE_SWITCH_CONFIRM]		= "Switch to %s?",
	[S_FIRMWARE_RESTARTING]			= "Restarting",
	[S_ACT_SWITCH]				= "Switch",
	[S_NOT_SET_UP]				= "not set up",
	[S_SETUP_MODE]				= "setup mode",
	[S_WIFI]				= "Wi-Fi",
	[S_WIFI_SETUP]				= "Wi-Fi setup",
	[S_WIFI_SETUP_START]			= "Starts access point %s",
	[S_WIFI_SETUP_CONFIRM]			= "Start Wi-Fi setup?",
	[S_WIFI_SETUP_ACTIVE]			= "Wi-Fi setup active",
	[S_WIFI_SETUP_JOIN]			= "Join Wi-Fi %s",
	[S_WIFI_SETUP_OPEN]			= "Open %s",

	[S_CART_READING]			= "Reading",
	[S_CART_NOT_READ]			= "Not read",
	[S_CART_NONE]				= "No cassette",
	[S_CART_COUNT_FULL]			= "%s %u/%u",
	[S_CART_COUNT]				= "%s %u",
	[S_CART_UNKNOWN]			= "Unknown",
	[S_CART_UNKNOWN_TYPE]			= "Unknown cassette type",
	[S_CART_REWIND_CONFIRM]			= "Rewind to %u?",
	[S_CART_RESET]				= "Cassette reset",
	[S_CART_EMPTY]				= "Cassette empty",
	[S_CART_CHANGED]			= "Cassette changed",
	[S_CART_INSERT]				= "Insert a new cassette or start",
	[S_START_ANYWAY]			= "Start %s?",
	[S_CART_ABSENT]				= "No cassette: no dosing",
	[S_CART_PRIME]				= "New cassette: priming",
	[S_CART_PURGE]				= "Last cassette wash: purging",

	[S_PREFILL]				= "Filling tank",
	[S_STARTING]				= "Starting",
	[S_CANCELLING]				= "Cancelling: draining",
	[S_PH_DRAIN]				= "Draining",
	[S_PH_FILL]				= "Filling",
	[S_PH_WASH]				= "Washing",
	[S_PH_RINSE]				= "Rinsing",
	[S_PH_DRY]				= "Drying",
	[S_PH_WAIT]				= "Waiting",
	[S_PH_UNKNOWN]				= "?",
	[S_RUN_WATER]				= "%d \xc2\xb0" "C",
	[S_PAUSED]				= "Paused",
	[S_PAUSE_WATER]				= "Tank not full",
	[S_FILL_TANK]				= "Fill the tank to start",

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
	[S_FAULT_INTERRUPTED]			= "Cycle interrupted",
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
	[S_LINK_NO_REPLY]			= "No reply for %lu s",
	[S_UPD_FAILED]				= "Failed: %s, %s",
	[S_UPD_PROGRESS]			= "%s %u %%",

	[S_CONFIRM_UPDATE]			= "Install update?",
	[S_CONFIRM_SETTING]			= "Change setting?",
	[S_CONFIRM_TIMEOUT]			= "Rejected in %u:%02u min",
	[S_CONFIRM_DONE]			= "Confirmed",
	[S_CONFIRM_REJECTED]			= "Rejected",
	[S_UPDATE_VERSION]			= "%s \xe2\x86\x92 %s",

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
