// Screen layout: status bar, text lines, progress bar, message line, test pattern; text formatting. LVGL task
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "cycles.h"
#include "strings.h"

// Light theme: dark colours on this panel suffer most from the narrow viewing angle
#define COL_BG			0xebe7e0
#define COL_TEXT		0x1c1b1f
#define COL_MUTED		0x5d5a55
#define COL_DIM			0x989593	// COL_TEXT at 40 % on COL_BG: inactive status symbols
#define COL_TRACK		0xd2cdc4
#define COL_ACCENT		0x00639b
#define COL_WARN		0x8a5100
#define COL_FAULT		0xb3261e

enum line { LINE_MAIN, LINE_SUB, LINE_DETAIL, LINE_EXTRA, LINE_HINT, LINE_COUNT };

void lay_build(void);
// Frame: lay_begin() clears all lines, main colour and bar; lay_end() applies them and the message line
void lay_begin(const struct app_state *s);
void lay_end(void);
__attribute__((format(printf, 2, 3)))
void lay_text(enum line l, const char *fmt, ...);
void lay_str(enum line l, enum str_id id);
void lay_colour(uint32_t rgb);
// -1: hidden
void lay_bar(int percent);
// Replaces the hint line for 3 s
__attribute__((format(printf, 1, 2)))
void lay_msg(const char *fmt, ...);
void lay_pattern(bool on);

void fmt_duration(char *buf, size_t len, unsigned s);
void fmt_time(char *buf, size_t len, unsigned s);
void fmt_temp(char *buf, size_t len, int16_t dc);
// Finish time for a cycle of s seconds from now; false without valid wall time
bool fmt_ready(char *buf, size_t len, unsigned s);
const char *cycle_title(const struct cycle_sel *sel);
void cycle_summary(char *buf, size_t len, const struct cycle_sel *sel);
