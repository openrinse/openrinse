// Montserrat 14/20/28 with tabular digits: changing numbers do not move the text after them
#pragma once

#include "lvgl.h"

extern const lv_font_t *font_14, *font_20, *font_28;

// Before the first label; falls back to the built-in fonts if a font has an unexpected layout
void fonts_init(void);
