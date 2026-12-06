// Material 3 inspired wavy linear progress
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#define WAVE_HEIGHT		14
#define WAVE_MAX		10000	// equivalent to 100%
#define WAVE_FOLLOW_MS	1000	// 

lv_obj_t *wave_create(lv_obj_t *parent);
// value 0..WAVE_MAX. Interpolates over WAVE_FOLLOW_MS with faster ease for large jumps. 
// wavy: animated wave, flat otherwise
void wave_set(lv_obj_t *w, unsigned value, uint32_t active, uint32_t track, bool wavy);
