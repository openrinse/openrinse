// Link messages: type ids, codes and payload encoding. Byte layouts: docs/link-protocol.md.
//
// Every reply has type = request type | LINK_REPLY and the request's sequence number. Reply payload byte 0
// is a result code; data follows only if the result is LINK_RES_OK.
//
// Encoders return the payload length. Decoders return false on a length or structure mismatch; they do not
// check value ranges (done by the receiver). STATUS and INFO decoders accept trailing bytes: fields appended by a
// newer peer are ignored.
//
// LINK_PROTO is the message set version, reported in INFO at a fixed offset. It changes on incompatible message
// changes; appended fields and new capability bits do not change it. LINK_VERSION (link.h) is the frame format.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "link.h"

#define LINK_PROTO		2

enum link_type {
	LINK_STATUS_REQ		= 0x01,
	LINK_INFO_REQ		= 0x02,
	LINK_LOG_READ		= 0x03,
	LINK_CART_READ		= 0x04,

	LINK_START		= 0x10,
	LINK_PAUSE		= 0x11,
	LINK_RESUME		= 0x12,
	LINK_CANCEL		= 0x13,
	LINK_DOOR_RELEASE	= 0x14,
	LINK_LED		= 0x15,
	LINK_CART_WRITE		= 0x16,
	LINK_SERVICE_OUTPUT	= 0x17,
	LINK_RECIPE		= 0x18,
	LINK_DEBUG		= 0x19,	// payload: enum link_debug_op; idle only
};

enum link_debug_op {
	LINK_DBG_STALL		= 1,	// main loop stops with all outputs off: IWDG reset test
};

#define LINK_REPLY		0x80

// Commands (0x10..0x7f) change state; a retransmission is answered from the reply cache.
static inline bool link_type_is_command(uint8_t type)
{
	return type >= 0x10 && type < LINK_REPLY;
}

enum link_result {
	LINK_RES_OK		= 0,
	LINK_RES_BAD_LENGTH	= 1,
	LINK_RES_UNKNOWN_TYPE	= 2,
	LINK_RES_BAD_STATE	= 3,
	LINK_RES_BAD_PARAM	= 4,
	LINK_RES_FAULT		= 5,
	LINK_RES_DOOR_OPEN	= 6,
	LINK_RES_RECIPE_INVALID	= 7,
	LINK_RES_HW_ERROR	= 8,
};

enum link_state {
	LINK_ST_IDLE		= 0,
	LINK_ST_PREFILL		= 1,
	LINK_ST_RUNNING		= 2,
	LINK_ST_PAUSED		= 3,
	LINK_ST_CANCELLING	= 4,
};

enum link_pause {
	LINK_PAUSE_NONE		= 0,
	LINK_PAUSE_USER		= 1,
	LINK_PAUSE_DOOR		= 2,
	LINK_PAUSE_WATER	= 3,
};

enum link_phase_type {
	LINK_PH_EMPTY		= 0,	// drain; wash pump for the first 5 s
	LINK_PH_DRAIN		= 1,	// drain only
	LINK_PH_FILL		= 2,	// 5 s delay, then fill pump
	LINK_PH_BATH		= 3,
	LINK_PH_BATH_PULSED	= 4,	// wash pump 4 s on / 2 s off
	LINK_PH_DRY		= 5,
	LINK_PH_WAIT		= 6,	// all off
	LINK_PH_DOOR_DRY	= 7,
	LINK_PH_COUNT
};

// Phase flags, bits 4..7 of the encoded phase type byte
#define LINK_PH_TYPE_MASK	0x0f
#define LINK_PHF_HEAT_ONCE	0x10	// one heat-up to the setpoint, no re-heating
#define LINK_PHF_RINSE_LATE	0x20	// rinse-aid dose starts at LINK_RINSE_LATE_S
#define LINK_PHF_PRIME		0x40	// EMPTY/DRAIN doses, only with LINK_START_PRIME
#define LINK_PHF_PURGE		0x80	// EMPTY/DRAIN doses, only with LINK_START_PURGE

#define LINK_RINSE_LATE_S	300

enum link_fill {
	LINK_FILL_NV		= 0,	// tank filled by hand
	LINK_FILL_YV		= 1,	// tank filled by inlet valve
};

enum link_recipe_id {
	LINK_RCP_DAILY		= 0,
	LINK_RCP_DRAIN		= 1,
	LINK_RCP_EXPRESS	= 2,
	LINK_RCP_GLASS		= 3,
	LINK_RCP_ECO		= 4,
	LINK_RCP_ECO2		= 5,
	LINK_RCP_INTENSIVE	= 6,
	LINK_RCP_MAINTENANCE	= 7,
	LINK_RCP_FRUIT		= 8,
	LINK_RCP_FLUSH		= 9,
	LINK_RCP_COUNT,
	LINK_RCP_UPLOADED	= 0xff,
};

#define LINK_START_NO_DOSE	0x01
#define LINK_START_PRIME	0x02	// new cassette: doses of LINK_PHF_PRIME phases
#define LINK_START_PURGE	0x04	// last cassette cycle: doses of LINK_PHF_PURGE phases

// Output bits, identical to enum hw_output
enum link_output {
	LINK_OUT_HEATER,
	LINK_OUT_WASH_PUMP,
	LINK_OUT_DRAIN_PUMP,
	LINK_OUT_FILL_PUMP,
	LINK_OUT_INLET_VALVE,
	LINK_OUT_DOSE_DETERGENT,
	LINK_OUT_DOSE_RINSE,
	LINK_OUT_DOOR_RELEASE,
	LINK_OUT_COUNT
};

#define LINK_OUT_NONE		0xff

#define LINK_IN_DOOR_OPEN	0x01
#define LINK_IN_TANK_FULL	0x02
#define LINK_IN_DET_SENSE	0x04	// detergent pump sense: low while the pump runs
#define LINK_IN_RINSE_SENSE	0x08	// rinse-aid pump sense
#define LINK_IN_UV_LOW		0x10

#define LINK_FL_INTERRUPTED	0x01	// last reset happened during a cycle
#define LINK_FL_HEATER_LOCK	0x02
#define LINK_FL_NTC_VALID	0x04
#define LINK_FL_FILL_YV		0x08
#define LINK_FL_NO_DOSE		0x10
#define LINK_FL_LINK_LOST	0x20	// link was lost since the previous STATUS
#define LINK_FL_DOSED		0x40	// a dosing pump ran since the last START
#define LINK_FL_START_DELAY	0x80	// PREFILL: outputs held off for the first 3 s after START

// Capabilities in INFO: optional features of the power board firmware and hardware
#define LINK_CAP_LED_LEVEL	0x0001	// LED brightness and fades (LINK_LED_LEN payload)
#define LINK_CAP_DOSE_SENSE	0x0002	// dosing pump sense inputs
#define LINK_CAP_UPLOAD		0x0004	// RECIPE and LINK_RCP_UPLOADED
#define LINK_CAP_DOSED		0x0008	// LINK_FL_DOSED
#define LINK_CAP_LED_RGB	0x0010	// LED colour levels (LINK_LED_RGB_LEN payload)
#define LINK_CAP_DOSE_COAST	0x0020	// LINK_EV_DOSE_COAST

#define LINK_TEMP_INVALID	INT16_MIN
#define LINK_PHASE_NONE		0xff

enum link_led_mode {
	LINK_LED_AUTO		= 0,
	LINK_LED_FIXED		= 1,
};

// Event log codes: events 0x01..0x3f, faults 0x40..0x7f
enum link_event {
	LINK_EV_BOOT		= 0x01,	// a: reset cause, b: boot count
	LINK_EV_LOG_CORRUPT	= 0x02,
	LINK_EV_CYCLE_START	= 0x03,	// a: recipe id, b: start flags << 8 | fill mode
	LINK_EV_PHASE		= 0x04,	// a: phase type, b: temperature [0.1 °C]
	LINK_EV_CYCLE_END	= 0x05,	// a: end reason, b: active cycle time [s]
	LINK_EV_PAUSE		= 0x06,	// a: pause reason
	LINK_EV_RESUME		= 0x07,
	LINK_EV_CANCEL		= 0x08,
	LINK_EV_LINK_LOST	= 0x09,
	LINK_EV_LINK_UP		= 0x0a,
	LINK_EV_HEATER		= 0x0b,	// a: 1 on / 0 off, b: temperature [0.1 °C]
	LINK_EV_SERVICE		= 0x0c,	// a: output, b: duration [ms]
	LINK_EV_CLOCK		= 0x0d,
	// Dosing pump coast-down after switch-off: a: bit 15 rinse-aid pump, bit 14 incomplete (pump switched again or
	// edge storm), bits 0..13 own sense edges later than 1 ms; b: last of them [0.1 ms], 0 none
	LINK_EV_DOSE_COAST	= 0x0e,	// a: clock source (hw_clock_source), logged when not HSE

	LINK_FAULT_NTC_OPEN	= 0x40,	// a: mV
	LINK_FAULT_NTC_SHORT	= 0x41,	// a: mV
	LINK_FAULT_NTC_RANGE	= 0x42,	// a: mV
	LINK_FAULT_OVERTEMP	= 0x43,	// a: temperature, b: limit [0.1 °C]
	LINK_FAULT_HEAT_NO_EFFECT = 0x44,	// a: rise in window, b: temperature [0.1 °C]
	LINK_FAULT_HEAT_ON_TIME	= 0x45,	// reserved, unused
	LINK_FAULT_HEAT_TOTAL	= 0x46,	// reserved, unused
	LINK_FAULT_PHASE_TIME	= 0x47,	// a: phase index, b: nominal duration [s]
	LINK_FAULT_CYCLE_TIME	= 0x48,	// a: active cycle time [s]
	LINK_FAULT_OUTPUTS	= 0x49,	// a: refused outputs, b: requested outputs
	LINK_FAULT_VALVE_TIME	= 0x4a,	// a: valve on-time [s]
	LINK_FAULT_AUX_INPUT	= 0x4b,	// a: bit 0 detergent, bit 1 rinse-aid pump sense
	LINK_FAULT_DOOR_RELEASE	= 0x4c,	// a: on-time [ms]
	LINK_FAULT_WATCHDOG	= 0x4d,	// reset by IWDG
	LINK_FAULT_INTERRUPTED	= 0x4e,	// a: recipe id, b: phase index at reset
};

#define LINK_FAULT_NONE		0

enum link_end {
	LINK_END_DONE		= 0,
	LINK_END_CANCELLED	= 1,
	LINK_END_ABORTED	= 2,	// fault
	LINK_END_START_FAILED	= 3,
};

struct link_status {
	uint8_t state;
	uint8_t pause_reason;
	uint8_t recipe;
	uint8_t phase;
	uint8_t phase_type;
	uint16_t phase_elapsed_s;
	uint16_t phase_total_s;
	uint16_t remaining_s;
	int16_t temp_dc;
	uint8_t setpoint_c;
	uint8_t inputs;
	uint16_t outputs;
	uint8_t fault;
	uint8_t flags;
	uint16_t log_head;
};

struct link_info {
	uint8_t fw_major;
	uint8_t fw_minor;
	uint8_t fw_patch;
	uint8_t proto;
	uint32_t build_id;
	uint8_t reset_cause;
	uint8_t boot_count;
	uint32_t uptime_ms;
	uint16_t rx_errors;
	uint16_t caps;
	uint16_t mcu_id;	// DBGMCU_IDCODE DEV_ID
	uint16_t flash_kb;
};

struct link_log_entry {
	uint32_t t_ms;
	uint16_t a;
	uint16_t b;
	uint8_t code;
	uint8_t phase;
	uint8_t boot;
};

#define LINK_LOG_MAX		3

struct link_log {
	uint16_t head;
	uint16_t first;
	uint8_t count;
	struct link_log_entry e[LINK_LOG_MAX];
};

struct link_log_read {
	uint16_t from;
};

#define LINK_CART_READ_MAX	32
#define LINK_CART_WRITE_MAX	16
#define LINK_CART_SIZE		256
#define LINK_CART_PAGE		16

struct link_cart {
	uint8_t addr;
	uint8_t len;
	uint8_t data[LINK_CART_READ_MAX];
};

struct link_cart_read {
	uint8_t addr;
	uint8_t len;
};

struct link_start {
	uint8_t recipe;
	uint8_t fill;
	uint8_t flags;
	uint8_t phases;		// uploaded recipe only
	uint16_t crc;		// uploaded recipe only: CRC-16 over the encoded phases
	bool dose_scaled;	// long form; short form: 100 %
	uint16_t dose_pct[2];	// detergent, rinse aid: % of the bath doses, 0..LINK_DOSE_PCT_MAX
};

#define LINK_DOSE_PCT_MAX	500

#define LINK_PHASE_LEN		8
#define LINK_RECIPE_CHUNK	5

struct link_phase {
	uint8_t type;		// enum link_phase_type | LINK_PHF_*
	uint8_t setpoint_c;	// 0 = no heating
	uint16_t time_s;
	uint16_t detergent;	// 100 ms
	uint16_t rinse;		// 100 ms
};

struct link_recipe {
	uint8_t index;
	uint8_t count;
	struct link_phase ph[LINK_RECIPE_CHUNK];
};

struct link_door_release {
	uint16_t ms;
};

#define LINK_LED_SHORT_LEN	2	// decodes as brightness LINK_LED_FULL, fade 0
#define LINK_LED_LEN		5
#define LINK_LED_RGB_LEN	8	// LINK_LED_LEN + red, green, blue levels; colour bits ignored
#define LINK_LED_FULL		255

struct link_led {
	uint8_t mode;
	uint8_t rgb;
	uint8_t brightness;
	uint16_t fade_ms;
	bool levels;		// LINK_LED_RGB_LEN form: fixed colour from level[] instead of rgb
	uint8_t level[3];	// red, green, blue 0..255
};

struct link_service {
	uint8_t output;		// LINK_OUT_NONE stops
	uint16_t ms;
};

void link_enc_phase(const struct link_phase *ph, uint8_t *p);
void link_dec_phase(const uint8_t *p, struct link_phase *ph);

uint8_t link_enc_result(uint8_t *p, uint8_t result);
// Returns the result code of a reply, LINK_RES_BAD_LENGTH for an empty payload.
uint8_t link_reply_result(const uint8_t *p, uint8_t len);

uint8_t link_enc_status(const struct link_status *s, uint8_t *p);
bool link_dec_status(const uint8_t *p, uint8_t len, struct link_status *s);

uint8_t link_enc_info(const struct link_info *s, uint8_t *p);
bool link_dec_info(const uint8_t *p, uint8_t len, struct link_info *s);

uint8_t link_enc_log(const struct link_log *s, uint8_t *p);
bool link_dec_log(const uint8_t *p, uint8_t len, struct link_log *s);

uint8_t link_enc_cart(const struct link_cart *s, uint8_t *p);
bool link_dec_cart(const uint8_t *p, uint8_t len, struct link_cart *s);

uint8_t link_enc_log_read(const struct link_log_read *s, uint8_t *p);
bool link_dec_log_read(const uint8_t *p, uint8_t len, struct link_log_read *s);

uint8_t link_enc_cart_read(const struct link_cart_read *s, uint8_t *p);
bool link_dec_cart_read(const uint8_t *p, uint8_t len, struct link_cart_read *s);

uint8_t link_enc_cart_write(const struct link_cart *s, uint8_t *p);
bool link_dec_cart_write(const uint8_t *p, uint8_t len, struct link_cart *s);

uint8_t link_enc_start(const struct link_start *s, uint8_t *p);
bool link_dec_start(const uint8_t *p, uint8_t len, struct link_start *s);

uint8_t link_enc_recipe(const struct link_recipe *s, uint8_t *p);
bool link_dec_recipe(const uint8_t *p, uint8_t len, struct link_recipe *s);

uint8_t link_enc_door_release(const struct link_door_release *s, uint8_t *p);
bool link_dec_door_release(const uint8_t *p, uint8_t len, struct link_door_release *s);

// link_enc_led: short form, mode and colour only. link_enc_led_ext: LINK_LED_LEN, with levels LINK_LED_RGB_LEN
uint8_t link_enc_led(const struct link_led *s, uint8_t *p);
uint8_t link_enc_led_ext(const struct link_led *s, uint8_t *p);
bool link_dec_led(const uint8_t *p, uint8_t len, struct link_led *s);

uint8_t link_enc_service(const struct link_service *s, uint8_t *p);
bool link_dec_service(const uint8_t *p, uint8_t len, struct link_service *s);
