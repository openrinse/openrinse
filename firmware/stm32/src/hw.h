// Board interface of the power board (STM32F030R8T6). Implemented in src/board/ for the target and by a
// simulation in test/ for host tests. Core logic (src/core/) uses only this interface.
//
// All functions are non-blocking unless stated otherwise.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum hw_output {
	HW_OUT_HEATER,		// PC4
	HW_OUT_WASH_PUMP,	// PC5
	HW_OUT_DRAIN_PUMP,	// PC3
	HW_OUT_FILL_PUMP,	// PB0 + PB12
	HW_OUT_INLET_VALVE,	// PA6
	HW_OUT_DOSE_DETERGENT,	// PF4
	HW_OUT_DOSE_RINSE,	// PF5
	HW_OUT_DOOR_RELEASE,	// PA7
	HW_OUT_COUNT
};

#define HW_OUT_BIT(o) (1u << (o))

enum hw_reset_cause {
	HW_RESET_POWER_ON,
	HW_RESET_PIN,
	HW_RESET_SOFTWARE,
	HW_RESET_IWDG,
	HW_RESET_WWDG,
	HW_RESET_LOW_POWER,
	HW_RESET_OPTION_LOAD,
	HW_RESET_UNKNOWN,
};

struct hw_inputs {
	bool door_open;		// PB2 low
	bool tank_full;		// PA1 high
	uint8_t aux;		// bit 0 detergent, bit 1 rinse-aid pump sense (PB6, PB7), low while the pump runs
	bool uv_detect_low;	// PF7 low
	uint16_t ntc_mv;	// NTC divider voltage, averaged; 0 until the first conversion set is complete
};

void hw_init(void);

uint32_t hw_millis(void);

// Outputs: bit n of mask = enum hw_output n. Bits not set are switched off.
// The door EXTI handler switches all outputs off directly; while the door is open, hw_outputs_apply()
// keeps all outputs off regardless of mask.
void hw_outputs_apply(uint16_t mask);
// Outputs stay off after a door opening until this is called with the door closed (core: after debounce)
void hw_door_rearm(void);
uint16_t hw_outputs_state(void);

void hw_inputs_read(struct hw_inputs *in);

// Interior RGB LED, PWM duty per channel: red PC6, green PC7, blue PC8 (TIM3 CH1..3); 0 off, 255 on
#define HW_LED_FULL		255u
#define HW_LED_RED		0x4u
#define HW_LED_GREEN		0x2u
#define HW_LED_BLUE		0x1u

void hw_led_level(uint8_t r, uint8_t g, uint8_t b);

static inline uint8_t hw_led_bit_level(uint8_t rgb, uint8_t bit, uint8_t level)
{
	return (rgb & bit) ? level : 0;
}

// Colour bits HW_LED_RED/GREEN/BLUE, full level
static inline void hw_led_set(uint8_t rgb)
{
	hw_led_level(hw_led_bit_level(rgb, HW_LED_RED, HW_LED_FULL), hw_led_bit_level(rgb, HW_LED_GREEN, HW_LED_FULL),
		     hw_led_bit_level(rgb, HW_LED_BLUE, HW_LED_FULL));
}

// Buzzer on PB1 (TIM14 CH1); 0 = off
void hw_buzzer(uint16_t hz);

// Link, 8N1, OPENRINSE_LINK_BAUD (default 115200). Build option OPENRINSE_LINK_PORT: TTL pair USART2 PA14/PA15
// (default) or RS485 USART1 PA9/PA10, DE PA12.
size_t hw_link_read(uint8_t *buf, size_t max);
bool hw_link_write(const uint8_t *buf, size_t len);	// false while a previous frame is still sending

// Diagnostic, called just before a dosing output is switched. The board timestamps dosing pump sense edges (1 us) for 400 ms
// after the call and prints one line per switch on the debug UART; edges while the pump runs are counted.
void hw_dose_switching(enum hw_output out, bool on);

// Coast-down of a dosing pump after a switch-off that followed at least HW_COAST_RUN_MIN_MS on-time
#define HW_COAST_RUN_MIN_MS	500u
#define HW_COAST_MIN_US		1000u	// earlier edges are switching transients

struct hw_coast {
	uint16_t edges;		// own sense edges later than HW_COAST_MIN_US in the 400 ms window
	uint32_t last_us;	// last of them, 0 without
	bool incomplete;	// pump switched again in the window, or edge storm
};

// Takes the latest result of pump 0 (detergent) or 1 (rinse aid); false if none since the last call
bool hw_coast_take(unsigned pump, struct hw_coast *c);

// Debug text on the UART not used by the link, transmit only, 115200 8N1; drops data when its buffer is full
void hw_debug_write(const char *s, size_t len);

// Cartridge EEPROM (I2C1, PB8/PB9, 7-bit address 0x50). Blocking, bounded to 20 ms per call.
bool hw_eeprom_read(uint8_t addr, uint8_t *buf, size_t len);
bool hw_eeprom_write(uint8_t addr, const uint8_t *buf, size_t len);

// System clock source: 0 HSE, 1 HSI (HSE failed at boot), 2 HSI (HSE failed in operation), 3 HSI 8 MHz (no PLL)
uint8_t hw_clock_source(void);

// DBGMCU_IDCODE DEV_ID (0x440 for STM32F030x8) and flash size [KiB], identify the power board variant
uint16_t hw_mcu_id(void);
uint16_t hw_flash_kb(void);

enum hw_reset_cause hw_reset_cause(void);
void hw_watchdog_kick(void);
