// Persistent event log: ring of 32-byte records in the "log" partition
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link_msg.h"

enum evlog_src {
	EVLOG_SRC_ESP,
	EVLOG_SRC_STM32,	// code: enum link_event
	EVLOG_SRC_DOSE,		// STM32 debug line "dose ...", struct evlog_dose
};

// Codes of evlog_esp and evlog_setting are stored in the log: append only
enum evlog_esp {
	EV_ESP_BOOT = 1,	// a: esp_reset_reason, b: consecutive crash resets
	EV_ESP_COREDUMP,	// a: exception PC, b: caller PC
	EV_ESP_SAFE_MODE,	// a: consecutive crash resets
	EV_LINK_UP,		// a: time without link [ms]
	EV_LINK_LOST,
	EV_STM32_RESET,		// reset by the ESP after link loss
	EV_STM32_NRST,		// NRST low not caused by the ESP; a: count
	EV_STM32_INFO,		// a: version major << 16 | minor << 8 | patch, b: build id
	EV_STM32_MISMATCH,	// a: embedded version, b: embedded build id
	EV_STM32_LOG_GAP,	// a: lost entries
	EV_UPDATE_START,	// a: image size, b: enum stm32_upd_source
	EV_UPDATE_OK,		// a: image size, b: duration [ms]
	EV_UPDATE_FAIL,		// a: step, b: error
	EV_OTA_WRITTEN,		// a: image size, b: enum update_src
	EV_OTA_FAIL,		// a: bytes written, b: enum update_fail
	EV_OTA_VALID,
	EV_CMD_FAIL,		// a: message type, b: result, negative: no reply
	EV_CONFIG,		// a: enum evlog_setting << 24 | value (string: length), b: enum setting_src
	EV_REMOTE_REFUSED,	// network start refused, remote_start off; a: enum cycle_id
	EV_CART_USE,		// cassette counter decremented at cycle start; a: count after, b: count before
	EV_CART_RESTORE,	// start refused after the decrement, counter written back; a: count, b: write result
	EV_CART_NO_DOSE,	// cycle started without dosing; a: 0 cassette empty, 1 no cassette
	EV_CART_REWIND,		// a: count, b: enum cmd_src
	EV_CART_PRIME,		// new cassette, prime requested; a: count before the cycle
	EV_CART_PURGE,		// last cassette cycle, purge requested; a: count before the cycle
	EV_STM32_INCOMPATIBLE,	// a: STM32 protocol, b: expected protocol
	EV_TIME_SYNC,		// first SNTP synchronisation since boot; a: Unix time [s]
	EV_CONFIG_STORE_FAIL,	// setting not written to NVS; a: enum evlog_setting, b: esp_err_t
	EV_AUTH_FAIL,		// wrong password; a: enum cmd_src, b: peer IPv4 (network byte order), 0 unknown
	EV_AUTH_CHANGE,		// a: 1 password set, 0 cleared
	EV_WIFI_PORTAL,		// setup access point; a: enum wifi_portal_reason (0: stopped), b: station failures
	EV_WIFI_CREDENTIALS,	// new station credentials stored; a: SSID length, b: enum wifi_cred_src
	EV_MQTT,		// broker connection; a: 1 connected, 0 lost
	EV_CONFIRM,		// device confirmation finished; a: enum confirm_type, b: enum confirm_result
	EV_OTA_INSTALL,		// ESP image set as boot partition, restart follows; a: enum update_src
};

enum evlog_setting {
	EVLOG_SET_REMOTE_START = 1,
	EVLOG_SET_DOSE_WITHOUT_CASSETTE,
	EVLOG_SET_STANDBY_S,
	EVLOG_SET_FILL,
	EVLOG_SET_HIDDEN_CYCLES,
	EVLOG_SET_TZ,
	EVLOG_SET_NTP,
	EVLOG_SET_RECENT_CYCLE,
	EVLOG_SET_WIFI_SSID,
	EVLOG_SET_WIFI_PASS,
	EVLOG_SET_MQTT_URI,
	EVLOG_SET_MQTT_USER,
	EVLOG_SET_MQTT_PASS,
	EVLOG_SET_MQTT_PREFIX,
	EVLOG_SET_UPDATE_CONFIRM,
	EVLOG_SET_UPDATE_CHECK,
	EVLOG_SET_UPDATE_REPO,
	EVLOG_SET_UPDATE_URL,
	EVLOG_SET_FINISH_MELODY,
	EVLOG_SET_START_MELODY,
	EVLOG_SET_FAULT_MELODY,
	EVLOG_SET_ATTENTION_MELODY,
	EVLOG_SET_KEY_SOUND,
	EVLOG_SET_DOSE_DETERGENT_PCT,
	EVLOG_SET_DOSE_RINSE_PCT,
	EVLOG_SET_LED_MODE,
	EVLOG_SET_LED_COLOUR,
	EVLOG_SET_PUMP_CHECK,
};

struct evlog_rec {
	uint32_t seq;
	uint32_t time;			// EVLOG_TIME_UNIX: Unix time [s], else ESP uptime [ms]
	uint32_t a;
	uint32_t b;
	uint32_t stm_ms;
	uint16_t esp_boot;
	uint16_t stm_idx;
	uint8_t src;
	uint8_t code;
	uint8_t stm_phase;
	uint8_t stm_boot;
	uint16_t flags;			// EVLOG_TIME_UNIX; dose records: EVLOG_DOSE_*
	uint16_t crc;
};

enum evlog_pump {
	EVLOG_PUMP_DET,
	EVLOG_PUMP_RINSE,
	EVLOG_PUMP_UNKNOWN,
};

#define EVLOG_DOSE_ON_UNKNOWN	2

#define EVLOG_TIME_UNIX		(1u << 15)	// valid wall time when the record was written
#define EVLOG_DOSE_CUT		(1u << 0)
#define EVLOG_DOSE_STORM	(1u << 1)
#define EVLOG_DOSE_LOST		(1u << 2)
#define EVLOG_DOSE_DROPPED	(1u << 3)
#define EVLOG_DOSE_RUN_STORM	(1u << 4)

// Stored as: code pump, stm_phase on, a run_ms, b last_edge_us, stm_ms t_us, stm_idx run_edges,
// stm_boot edges, reserved flags
struct evlog_dose {
	uint8_t pump;		// enum evlog_pump
	uint8_t on;		// 0, 1, EVLOG_DOSE_ON_UNKNOWN
	uint8_t edges;		// n
	uint8_t flags;		// EVLOG_DOSE_*
	uint16_t run_edges;
	uint32_t run_ms;
	uint32_t t_us;		// STM32 command time
	uint32_t last_edge_us;	// after the command
};

void evlog_init(void);
uint16_t evlog_esp_boot(void);
// Index of the newest stored STM32 entry; false if none is stored
bool evlog_last_stm32(uint16_t *idx);

void evlog_esp(uint8_t code, uint32_t a, uint32_t b);
void evlog_stm32(const struct link_log_entry *e, uint16_t idx);
void evlog_dose(const struct evlog_dose *d);

// Calls fn for the newest n records, oldest first
void evlog_each_latest(unsigned n, void (*fn)(const struct evlog_rec *r, void *arg), void *arg);
// time=<local ISO time>, unix=<s> without time zone data, or t=<uptime s>
void evlog_time(const struct evlog_rec *r, char *buf, size_t len);
size_t evlog_format(const struct evlog_rec *r, char *buf, size_t len);
uint32_t evlog_dropped(void);
