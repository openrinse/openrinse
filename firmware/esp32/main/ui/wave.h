// Wavy linear progress indicator (Material 3): active stroke up to the value, gap, flat track, stop dot. The wave
// moves and eases in and out when the wavy state changes, driven by its own LVGL timer. LVGL task.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#define WAVE_HEIGHT		14

lv_obj_t *wave_create(lv_obj_t *parent);
// wavy: moving wave, otherwise a flat stroke
void wave_set(lv_obj_t *w, unsigned percent, uint32_t active, uint32_t track, bool wavy);
