// Screen layout: status bar, text slots, meta, aside, chips, progress, page
// dots, key bar, message. Screens describe each frame between lay_begin() and lay_end(). LVGL task.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "app.h"
#include "cycles.h"
#include "fonts.h"
#include "uistrings.h"

// Material 3 light scheme, warm neutral surfaces. Light: dark colours suffer most from the panel viewing angle
#define COL_SURFACE		0xebe7e0
#define COL_SURFACE_HIGH	0xdcd6cd
#define COL_ON_SURFACE		0x1c1b1f
#define COL_ON_SURFACE_VAR	0x4f4b45
#define COL_OUTLINE		0x7d776f
#define COL_OUTLINE_VAR		0xc6c0b6
#define COL_DIM			0x989593	// on-surface at 40 %: inactive status symbols
#define COL_PRIMARY		0x00639b
#define COL_ON_PRIMARY		0xffffff
#define COL_PRIMARY_CONT	0xcde5ff
#define COL_ON_PRIMARY_CONT	0x001d32
#define COL_WARN		0x8a5100	// tertiary
#define COL_WARN_CONT		0xffdcbe
#define COL_ON_WARN_CONT	0x2d1600
#define COL_ERROR		0xb3261e
#define COL_ERROR_CONT		0xf9dedc
#define COL_ON_ERROR_CONT	0x410e0b
#define COL_INVERSE		0x32302d
#define COL_ON_INVERSE		0xf4efe8

enum role { ROLE_NORMAL, ROLE_WARN, ROLE_ERROR, ROLE_COUNT };

// Overline (label), title (headline), body, detail (body, muted)
enum slot { SL_OVER, SL_TITLE, SL_BODY, SL_DETAIL, SL_COUNT };

#define LAY_CHIPS		3
#define LAY_SEGS		3

void lay_build(void);
void lay_begin(const struct app_state *s);
void lay_end(void);

__attribute__((format(printf, 2, 3)))
void lay_text(enum slot sl, const char *fmt, ...);
void lay_str(enum slot sl, enum str_id id);
// Colour of title icon, title, buttons and progress
void lay_role(enum role r);
// Icon before the title
void lay_icon(const char *icon);
// Larger title and icon (main menu entries)
void lay_hero(void);
// Secondary value at the right of the overline row, e.g. water temperature
__attribute__((format(printf, 2, 3)))
void lay_meta(const char *icon, const char *fmt, ...);
// Large value (display font: digits, ':', '.', '-') with a unit after it; replaces body and detail
void lay_big(const char *value, const char *unit);
// Secondary value right aligned on the baseline of the large value, e.g. finish time
__attribute__((format(printf, 1, 2)))
void lay_aside(const char *fmt, ...);
__attribute__((format(printf, 2, 3)))
void lay_chip(const char *icon, const char *fmt, ...);
// Chip at the right end of the chip row, apart from the others, e.g. finish time
__attribute__((format(printf, 2, 3)))
void lay_chip_end(const char *icon, const char *fmt, ...);
// Button group showing n values, sel selected (setting values)
void lay_segments(unsigned sel, unsigned n, const char *const *labels);
// Wavy progress 0..LAY_PROGRESS_MAX, updated about once per second (wave.h); wavy false: flat stroke
#define LAY_PROGRESS_MAX	10000
void lay_progress(unsigned value, bool wavy);
// Entry sel of a list of n: page dots, < and > arrows (none past the ends, no wrap). back: < on the first entry
// goes back, shown as "< Back"
void lay_list(unsigned sel, unsigned n, bool back);
// List that wraps around: both arrows always
void lay_list_wrap(unsigned sel, unsigned n);
// Dot of this entry in the warning colour
void lay_list_mark(unsigned entry);
// Key bar: single action of the OK key
void lay_ok(enum str_id action);
// Key bar: two options, < > move the selection, OK takes the selected one
void lay_options(unsigned sel, enum str_id a, enum str_id b);
// Replaces the key bar for 3 s
__attribute__((format(printf, 1, 2)))
void lay_msg(const char *fmt, ...);

void fmt_duration(char *buf, size_t len, unsigned s);
void fmt_time(char *buf, size_t len, unsigned s);
// Local time HH:MM of t, or of s seconds from now; false without valid wall time
bool fmt_clock(char *buf, size_t len, time_t t);
bool fmt_ready(char *buf, size_t len, unsigned s);
const char *cycle_title(const struct cycle_sel *sel);
// Duration and maximum temperature chips of a cycle; finish time chip at the right with valid wall time, for a
// start at start (0 or past: now)
void cycle_chips(const struct cycle_sel *sel, time_t start);
