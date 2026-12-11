// Screen interface. Menu screens form a navigation stack with the idle screen at the bottom. State screens are
// selected from the application state in a fixed order and override the stack. LVGL task only.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "app.h"
#include "commands.h"
#include "cycles.h"
#include "layout.h"

struct screen {
	// Menu screens: on push. State screens: when they become shown
	void (*enter)(void);
	void (*key)(uint8_t key, const struct app_state *s);
	void (*render)(const struct app_state *s);
	// State screens only
	bool (*active)(const struct app_state *s);
	// Optional; every tick before keys, whether shown or not
	void (*track)(const struct app_state *s);
	bool standby;			// standby allowed
	bool door_release;		// touch key releases the door
	bool local_ok;			// OK only from the device keys, not from key injection
};

extern const struct screen scr_idle, scr_custom, scr_settings, scr_visible, scr_network, scr_cassette;
extern const struct screen scr_empty;
extern const struct screen scr_stm32, scr_update, scr_link, scr_end, scr_fault, scr_pump, scr_paused, scr_running, scr_confirm;
extern const struct screen scr_wait;

void nav_push(const struct screen *scr);
void nav_pop(void);
void nav_home(void);

// Submits a device command; refusals are shown as messages. Results are shown by ui.c
bool ui_cmd(const struct cmd_req *rq);
bool ui_cmd_type(uint8_t type);
// Type of the queued or executing device command, CMD_COUNT if none
uint8_t ui_cmd_pending(void);
// CMD_START with the fill mode setting; asks for confirmation first if the cassette is empty
void start_cycle(const struct cycle_sel *sel, const struct app_state *s);
void start_cycle_now(const struct cycle_sel *sel);
void scr_empty_set(const struct cycle_sel *sel);

// Running and paused screens: cycle, temperature, remaining and finish time, progress
void run_frame(const struct app_state *s);
// Cassette type and count, or read state
void cart_summary(enum slot sl, const struct app_state *s);

// Menu lists: < > step without wrap, < on the first entry pops the screen; false for other keys
bool list_step(uint8_t *sel, uint8_t key, uint8_t n);
// Two options (lay_options): < selects the first, > the second; OK returns the selected one, otherwise -1
int option_key(uint8_t *sel, uint8_t key);
unsigned visible_count(void);
