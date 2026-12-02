// ST7789V panel (as firmware/esp32/main/ui/display.c) and the installer screen
#pragma once

#include <stddef.h>
#include <stdint.h>

enum display_style {
	STYLE_NORMAL,
	STYLE_DONE,
	STYLE_ERROR,
};

#define PROGRESS_NONE		255

void display_init(void);
// text: heading and up to 4 body lines, separated by '\n'
void display_show(uint8_t style, uint8_t progress, const char *text, size_t len);
// Progress bar of the current screen only
void display_progress(uint8_t progress);
// After an NRST pulse, which also resets the panel
void display_reinit(void);
