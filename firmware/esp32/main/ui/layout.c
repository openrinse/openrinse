#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_lvgl_port.h"
#include "esp_timer.h"

#include "display.h"
#include "fonts.h"
#include "layout.h"
#include "settings.h"
#include "wallclock.h"

#define TEXT_MAX		96
#define MSG_US			3000000

// Visible area behind the front bezel (test pattern photo, rev 2.4): about 5 px hidden left, right and top, 3 px
// at the bottom. Padding keeps about 7..10 px visible margin.
#define PAD_LEFT		15
#define PAD_RIGHT		12
#define PAD_TOP			12
#define PAD_BOTTOM		12
#define TANK_W			18
#define TANK_H			22	// same height as the cassette
#define TANK_X			38	// right edge to tank, leaves room for the Wi-Fi symbol
#define DROP_W			6
#define DROP_H			8
#define CASS_W			32
#define CASS_H			22
#define CASS_X			(TANK_X + TANK_W + 8)
#define NOTCH_W			10
#define NOTCH_H			5

#define PATTERN_LINES		20

static lv_obj_t *lbl_clock, *lbl_wifi, *tank, *tank_fill, *drop, *cass, *cass_notch, *cass_count, *bar, *pattern;
static lv_obj_t *lbl[LINE_COUNT];
static char lines[LINE_COUNT][TEXT_MAX];
static uint32_t colour, colour_shown;
static int percent;
static char msg[48];
static int64_t msg_until;

static void visible(lv_obj_t *o, bool show)
{
	if (show == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
		if (show)
			lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
		else
			lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
	}
}

static void set_text(lv_obj_t *l, const char *s)
{
	if (strcmp(lv_label_get_text(l), s))
		lv_label_set_text(l, s);
}

static void cass_colour(uint32_t rgb)
{
	static uint32_t shown = COL_TEXT;
	lv_color_t c = lv_color_hex(rgb);

	if (rgb == shown)
		return;
	shown = rgb;
	lv_obj_set_style_border_color(cass, c, 0);
	lv_obj_set_style_border_color(cass_notch, c, 0);
	lv_obj_set_style_text_color(cass_count, c, 0);
}

// Circle at the bottom, triangle to the tip; tangent points at 30 degrees
static void drop_draw(lv_event_t *e)
{
	lv_obj_t *o = lv_event_get_target(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_color_t col = lv_color_hex((uintptr_t)lv_obj_get_user_data(o));
	lv_area_t a;
	lv_draw_rect_dsc_t rd;
	lv_draw_triangle_dsc_t td;
	int32_t r = DROP_W / 2;

	lv_obj_get_coords(o, &a);
	lv_draw_rect_dsc_init(&rd);
	rd.bg_color = col;
	rd.radius = LV_RADIUS_CIRCLE;
	lv_area_t c = { a.x1, a.y2 - DROP_W + 1, a.x2, a.y2 };
	lv_draw_rect(layer, &rd, &c);

	lv_draw_triangle_dsc_init(&td);
	td.bg_color = col;
	td.p[0].x = a.x1 + r;
	td.p[0].y = a.y1;
	td.p[1].x = a.x1 + r - r * 866 / 1000;
	td.p[1].y = a.y2 - r - r / 2;
	td.p[2].x = a.x1 + r + r * 866 / 1000;
	td.p[2].y = td.p[1].y;
	lv_draw_triangle(layer, &td);
}

// Clock (only with valid wall time) left; cassette with remaining cycles, tank float and Wi-Fi right
static void status_bar(const struct app_state *s)
{
	bool cassette = s->link.status_valid && s->cart_valid && s->cart.present;
	bool full = s->link.st.inputs & LINK_IN_TANK_FULL;
	uintptr_t drop_col = full ? COL_TEXT : COL_DIM;
	char clock[8] = "", count[4];
	struct tm tm;

	if (wallclock_local(time(NULL), &tm))
		snprintf(clock, sizeof(clock), "%02d:%02d", tm.tm_hour, tm.tm_min);
	set_text(lbl_clock, clock);
	lv_obj_set_style_text_color(lbl_wifi, lv_color_hex(s->wifi_up ? COL_TEXT : COL_DIM), 0);
	visible(tank, s->link.status_valid && settings_get(SET_FILL) == LINK_FILL_NV);
	visible(tank_fill, full);
	if (drop_col != (uintptr_t)lv_obj_get_user_data(drop)) {
		lv_obj_set_user_data(drop, (void *)drop_col);
		lv_obj_invalidate(drop);
	}
	visible(cass, cassette);
	visible(cass_notch, cassette);
	if (cassette) {
		snprintf(count, sizeof(count), "%u", s->cart.count);
		set_text(cass_count, count);
		cass_colour(s->cart.count ? COL_TEXT : COL_FAULT);
	}
}

void lay_begin(const struct app_state *s)
{
	status_bar(s);
	for (int i = 0; i < LINE_COUNT; i++)
		lines[i][0] = 0;
	colour = COL_TEXT;
	percent = -1;
}

void lay_end(void)
{
	if (esp_timer_get_time() < msg_until)
		snprintf(lines[LINE_HINT], TEXT_MAX, "%s", msg);
	for (int i = 0; i < LINE_COUNT; i++)
		set_text(lbl[i], lines[i]);
	if (colour != colour_shown) {
		colour_shown = colour;
		lv_obj_set_style_text_color(lbl[LINE_MAIN], lv_color_hex(colour), 0);
	}
	visible(bar, percent >= 0);
	if (percent >= 0)
		lv_bar_set_value(bar, percent, LV_ANIM_OFF);
}

void lay_text(enum line l, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(lines[l], TEXT_MAX, fmt, ap);
	va_end(ap);
}

void lay_str(enum line l, enum str_id id)
{
	snprintf(lines[l], TEXT_MAX, "%s", str(id));
}

void lay_colour(uint32_t rgb)
{
	colour = rgb;
}

void lay_bar(int p)
{
	percent = p;
}

void lay_msg(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	msg_until = esp_timer_get_time() + MSG_US;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_align_t align, int y)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_width(l, LV_PCT(100));
	lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
	lv_label_set_text(l, "");
	lv_obj_align(l, align, 0, y);
	return l;
}

static void status_bar_build(lv_obj_t *scr)
{
	lbl_clock = lv_label_create(scr);
	lv_obj_set_style_text_font(lbl_clock, font_20, 0);
	lv_label_set_text(lbl_clock, "");
	lv_obj_align(lbl_clock, LV_ALIGN_TOP_LEFT, 0, 0);

	lbl_wifi = lv_label_create(scr);
	lv_obj_set_style_text_font(lbl_wifi, font_20, 0);
	lv_label_set_text(lbl_wifi, LV_SYMBOL_WIFI);
	lv_obj_align(lbl_wifi, LV_ALIGN_TOP_RIGHT, 0, 0);

	tank = lv_obj_create(scr);
	lv_obj_remove_style_all(tank);
	lv_obj_set_size(tank, TANK_W, TANK_H);
	lv_obj_set_style_border_width(tank, 2, 0);
	lv_obj_set_style_border_color(tank, lv_color_hex(COL_TEXT), 0);
	lv_obj_set_style_radius(tank, 3, 0);
	lv_obj_set_style_pad_all(tank, 2, 0);
	lv_obj_align(tank, LV_ALIGN_TOP_RIGHT, -TANK_X, 0);
	lv_obj_add_flag(tank, LV_OBJ_FLAG_HIDDEN);

	tank_fill = lv_obj_create(tank);
	lv_obj_remove_style_all(tank_fill);
	lv_obj_set_size(tank_fill, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(tank_fill, lv_color_hex(COL_ACCENT), 0);
	lv_obj_set_style_bg_opa(tank_fill, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(tank_fill, 1, 0);
	lv_obj_add_flag(tank_fill, LV_OBJ_FLAG_HIDDEN);

	drop = lv_obj_create(tank);
	lv_obj_remove_style_all(drop);
	lv_obj_set_size(drop, DROP_W, DROP_H);
	lv_obj_align(drop, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_user_data(drop, (void *)(uintptr_t)COL_DIM);
	lv_obj_add_event_cb(drop, drop_draw, LV_EVENT_DRAW_MAIN, NULL);

	cass = lv_obj_create(scr);
	lv_obj_remove_style_all(cass);
	lv_obj_set_size(cass, CASS_W, CASS_H);
	lv_obj_set_style_border_width(cass, 2, 0);
	lv_obj_set_style_border_color(cass, lv_color_hex(COL_TEXT), 0);
	lv_obj_set_style_radius(cass, 3, 0);
	lv_obj_align(cass, LV_ALIGN_TOP_RIGHT, -CASS_X, 0);
	lv_obj_add_flag(cass, LV_OBJ_FLAG_HIDDEN);

	cass_count = lv_label_create(cass);
	lv_obj_set_style_text_font(cass_count, font_14, 0);
	lv_label_set_text(cass_count, "");
	lv_obj_align(cass_count, LV_ALIGN_CENTER, 0, -1);

	// Indent between the two compartments, drawn over the bottom edge
	cass_notch = lv_obj_create(scr);
	lv_obj_remove_style_all(cass_notch);
	lv_obj_set_size(cass_notch, NOTCH_W, NOTCH_H);
	lv_obj_set_style_bg_color(cass_notch, lv_color_hex(COL_BG), 0);
	lv_obj_set_style_bg_opa(cass_notch, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(cass_notch, 2, 0);
	lv_obj_set_style_border_side(cass_notch, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT, 0);
	lv_obj_set_style_border_color(cass_notch, lv_color_hex(COL_TEXT), 0);
	lv_obj_align(cass_notch, LV_ALIGN_TOP_RIGHT, -(CASS_X + (CASS_W - NOTCH_W) / 2), CASS_H - NOTCH_H);
	lv_obj_add_flag(cass_notch, LV_OBJ_FLAG_HIDDEN);
}

void lay_build(void)
{
	lv_obj_t *scr = lv_screen_active();

	fonts_init();
	lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
	lv_obj_set_style_text_color(scr, lv_color_hex(COL_TEXT), 0);
	lv_obj_set_style_pad_top(scr, PAD_TOP, 0);
	lv_obj_set_style_pad_bottom(scr, PAD_BOTTOM, 0);
	lv_obj_set_style_pad_left(scr, PAD_LEFT, 0);
	lv_obj_set_style_pad_right(scr, PAD_RIGHT, 0);
	lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

	status_bar_build(scr);

	lbl[LINE_MAIN] = label(scr, font_28, LV_ALIGN_TOP_LEFT, 36);
	lbl[LINE_SUB] = label(scr, font_20, LV_ALIGN_TOP_LEFT, 80);
	lbl[LINE_DETAIL] = label(scr, font_14, LV_ALIGN_TOP_LEFT, 116);
	lbl[LINE_EXTRA] = label(scr, font_14, LV_ALIGN_TOP_LEFT, 140);
	lv_obj_set_style_text_color(lbl[LINE_EXTRA], lv_color_hex(COL_MUTED), 0);
	colour_shown = COL_TEXT;

	bar = lv_bar_create(scr);
	lv_obj_set_size(bar, LV_PCT(100), 14);
	lv_obj_align(bar, LV_ALIGN_TOP_LEFT, 0, 172);
	lv_bar_set_range(bar, 0, 100);
	lv_obj_set_style_bg_color(bar, lv_color_hex(COL_TRACK), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_bg_color(bar, lv_color_hex(COL_ACCENT), LV_PART_INDICATOR);
	lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);

	lbl[LINE_HINT] = label(scr, font_14, LV_ALIGN_BOTTOM_LEFT, 0);
	lv_obj_set_style_text_color(lbl[LINE_HINT], lv_color_hex(COL_MUTED), 0);
}

// ---- viewport test pattern ----

static lv_color_t pattern_colour(int i)
{
	if (i % 10 == 0)
		return lv_color_hex(0xff0000);
	if (i % 10 == 5)
		return lv_color_hex(0x0000ff);
	return lv_color_hex(i % 2 ? 0xffffff : 0x000000);
}

// 1 px outlines at insets 0..19 (red at 0 and 10, blue at 5 and 15, otherwise black/white alternating), centre
// cross. A photo of the panel shows which insets the bezel hides.
static void pattern_build(void)
{
	lv_obj_t *l;

	pattern = lv_obj_create(lv_layer_top());
	lv_obj_remove_style_all(pattern);
	lv_obj_set_size(pattern, LCD_H_RES, LCD_V_RES);
	lv_obj_set_style_bg_color(pattern, lv_color_hex(0x808080), 0);
	lv_obj_set_style_bg_opa(pattern, LV_OPA_COVER, 0);
	for (int i = 0; i < PATTERN_LINES; i++) {
		lv_obj_t *r = lv_obj_create(pattern);

		lv_obj_remove_style_all(r);
		lv_obj_set_pos(r, i, i);
		lv_obj_set_size(r, LCD_H_RES - 2 * i, LCD_V_RES - 2 * i);
		lv_obj_set_style_border_width(r, 1, 0);
		lv_obj_set_style_border_color(r, pattern_colour(i), 0);
		lv_obj_set_style_border_opa(r, LV_OPA_COVER, 0);
	}
	for (int v = 0; v < 2; v++) {
		lv_obj_t *c = lv_obj_create(pattern);

		lv_obj_remove_style_all(c);
		lv_obj_set_style_bg_color(c, lv_color_hex(0x000000), 0);
		lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
		lv_obj_set_size(c, v ? 1 : 41, v ? 41 : 1);
		lv_obj_set_pos(c, v ? LCD_H_RES / 2 : LCD_H_RES / 2 - 20, v ? LCD_V_RES / 2 - 20 : LCD_V_RES / 2);
	}
	l = lv_label_create(pattern);
	lv_obj_set_style_text_font(l, font_14, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(0x000000), 0);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_text(l, str(S_PATTERN));
	lv_obj_align(l, LV_ALIGN_CENTER, 0, 50);
}

void lay_pattern(bool on)
{
	if (on && !pattern) {
		pattern_build();
	} else if (!on && pattern) {
		lv_obj_delete(pattern);
		pattern = NULL;
	}
}

// ---- text formatting ----

void fmt_duration(char *buf, size_t len, unsigned s)
{
	unsigned min = (s + 30) / 60;

	if (min >= 60)
		snprintf(buf, len, str(S_DURATION_H), min / 60, min % 60);
	else
		snprintf(buf, len, str(S_DURATION_MIN), min);
}

void fmt_time(char *buf, size_t len, unsigned s)
{
	if (s >= 3600)
		snprintf(buf, len, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
	else
		snprintf(buf, len, "%u:%02u", s / 60, s % 60);
}

void fmt_temp(char *buf, size_t len, int16_t dc)
{
	if (dc == LINK_TEMP_INVALID)
		snprintf(buf, len, "--.-");
	else
		snprintf(buf, len, "%s%d.%d", dc < 0 ? "-" : "", (dc < 0 ? -dc : dc) / 10, (dc < 0 ? -dc : dc) % 10);
}

bool fmt_ready(char *buf, size_t len, unsigned s)
{
	struct tm tm;

	if (!wallclock_local(time(NULL) + s, &tm))
		return false;
	snprintf(buf, len, str(S_READY_AT), tm.tm_hour, tm.tm_min);
	return true;
}

const char *cycle_title(const struct cycle_sel *sel)
{
	static char buf[32];

	if (sel->id != CYC_CUSTOM)
		return cycle_get(sel->id)->name;
	snprintf(buf, sizeof(buf), str(S_CUSTOM_TITLE), sel->minutes, sel->temp_c);
	return buf;
}

void cycle_summary(char *buf, size_t len, const struct cycle_sel *sel)
{
	char d[16];
	uint8_t t = cycle_max_temp(sel);

	fmt_duration(d, sizeof(d), cycle_duration_s(sel));
	if (t)
		snprintf(buf, len, str(S_SUMMARY_HEAT), d, t);
	else
		snprintf(buf, len, str(S_SUMMARY_NO_HEAT), d);
}
