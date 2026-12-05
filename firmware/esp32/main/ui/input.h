// Buttons, touch key T7 and the input task
#pragma once

#include <stdbool.h>
#include <stdint.h>

// KEY_BACK: < held for HOLD_BACK_MS, after its KEY_PREV
enum key { KEY_PREV, KEY_NEXT, KEY_OK, KEY_TOUCH, KEY_BACK };

#define KEY_REMOTE		0x80	// flag: injected over the network

void input_init(void);
// Starts the input task: keys, panel reset check, light fades
void input_start(void);
// Queues a key as if pressed (/api/key); any task
void input_inject(uint8_t key);
// LVGL task: next key, false if none
bool input_key(uint8_t *key);
// Counts button presses and touches, including touches that produce no key
uint32_t input_count(void);
