#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_timer.h"

#include "display.h"
#include "layout.h"
#include "settings.h"
#include "wallclock.h"
#include "wave.h"

#define TEXT_MAX		96
#define SHORT_MAX		32
#define MSG_US			3000000

// Visible area behind the front bezel (test pattern photo, rev 2.4): about 5 px hidden left, right and top, 3 px
// at the bottom. Padding keeps about 7..10 px visible margin.
#define PAD_LEFT		15
#define PAD_RIGHT		12
#define PAD_TOP			12
#define PAD_BOTTOM		12
#define CONTENT_W		(LCD_H_RES - PAD_LEFT - PAD_RIGHT)

// Vertical grid in content coordinates (0..216)
#define Y_OVER			30
#define Y_TITLE			49
#define GAP_TITLE		4	// title line box to body
#define GAP_ROW			10	// text to chip row
#define Y_BIG			90
#define Y_WAVE			145
#define Y_DOTS			166
#define ROW_H			28
#define TAG_GAP			6
#define KEYBAR_H		34
#define BUTTON_GAP		8
#define DOTS_H			8
#define DOT			6
#define DOT_ACTIVE		16
#define DOT_GAP			6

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

struct role_col {
	uint32_t fg, cont, on_cont;
};

static const struct role_col roles[ROLE_COUNT] = {
	[ROLE_NORMAL]	= { COL_PRIMARY, COL_PRIMARY_CONT, COL_ON_PRIMARY_CONT },
	[ROLE_WARN]	= { COL_WARN, COL_WARN_CONT, COL_ON_WARN_CONT },
	[ROLE_ERROR]	= { COL_ERROR, COL_ERROR_CONT, COL_ON_ERROR_CONT },
};

struct tagged {
	const char *icon;
	char text[SHORT_MAX];
};

// Frame description, filled by the screen
static struct frame {
	char text[SL_COUNT][TEXT_MAX];
	const char *icon;
	enum role role;
	bool hero;
	struct tagged meta;
	char aside[SHORT_MAX];
	char big[16], unit[24];
	unsigned chips, segs;
	struct tagged chip[LAY_CHIPS], chip_end;
	int seg_sel;
	char seg[LAY_SEGS][SHORT_MAX];
	int progress;
	bool wavy;
	unsigned sel, n;
	bool list, back;
	enum str_id ok, option[2];
	int option_sel;
} f;

static struct {
	lv_obj_t *clock, *wifi, *tank, *tank_fill, *drop, *cass, *cass_notch, *cass_count;
} sb;

struct tag_obj {
	lv_obj_t *box, *icon, *text;
};

static lv_obj_t *txt[SL_COUNT], *icon, *big_row, *big[2], *unit;
static struct tag_obj meta, chip[LAY_CHIPS], chip_end;
static lv_obj_t *aside, *segs, *seg[LAY_SEGS], *seg_txt[LAY_SEGS];
static int32_t text_x;		// text column: right of the title icon
static lv_obj_t *chip_row;
static lv_obj_t *wave, *dots;
static lv_obj_t *keybar, *key_left, *key_right, *btn[2], *btn_txt[2], *snack, *snack_txt;
static lv_obj_t *pattern;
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

static void text_colour(lv_obj_t *o, uint32_t rgb)
{
	lv_color_t c = lv_color_hex(rgb);

	if (!lv_color_eq(lv_obj_get_style_text_color(o, 0), c))
		lv_obj_set_style_text_color(o, c, 0);
}

static void bg_colour(lv_obj_t *o, uint32_t rgb)
{
	lv_color_t c = lv_color_hex(rgb);

	if (!lv_color_eq(lv_obj_get_style_bg_color(o, 0), c))
		lv_obj_set_style_bg_color(o, c, 0);
}

static void border_colour(lv_obj_t *o, uint32_t rgb)
{
	lv_color_t c = lv_color_hex(rgb);

	if (!lv_color_eq(lv_obj_get_style_border_color(o, 0), c))
		lv_obj_set_style_border_color(o, c, 0);
}

// ---- status bar ----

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
	uintptr_t drop_col = full ? COL_ON_SURFACE : COL_DIM;
	char clock[8] = "", count[4];
	struct tm tm;

	if (wallclock_local(time(NULL), &tm))
		snprintf(clock, sizeof(clock), "%02d:%02d", tm.tm_hour, tm.tm_min);
	set_text(sb.clock, clock);
	text_colour(sb.wifi, s->wifi_up ? COL_ON_SURFACE : COL_DIM);
	visible(sb.tank, s->link.status_valid && settings_get(SET_FILL) == LINK_FILL_NV);
	visible(sb.tank_fill, full);
	if (drop_col != (uintptr_t)lv_obj_get_user_data(sb.drop)) {
		lv_obj_set_user_data(sb.drop, (void *)drop_col);
		lv_obj_invalidate(sb.drop);
	}
	visible(sb.cass, cassette);
	visible(sb.cass_notch, cassette);
	if (cassette) {
		uint32_t c = s->cart.count ? COL_ON_SURFACE : COL_ERROR;

		snprintf(count, sizeof(count), "%u", s->cart.count);
		set_text(sb.cass_count, count);
		border_colour(sb.cass, c);
		border_colour(sb.cass_notch, c);
		text_colour(sb.cass_count, c);
	}
}


// ---- frame ----

void lay_begin(const struct app_state *s)
{
	status_bar(s);
	memset(&f, 0, sizeof(f));
	f.progress = -1;
	f.option_sel = -1;
}

void lay_text(enum slot sl, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(f.text[sl], TEXT_MAX, fmt, ap);
	va_end(ap);
}

void lay_str(enum slot sl, enum str_id id)
{
	snprintf(f.text[sl], TEXT_MAX, "%s", str(id));
}

void lay_role(enum role r)
{
	f.role = r < ROLE_COUNT ? r : ROLE_NORMAL;
}

void lay_icon(const char *i)
{
	f.icon = i;
}

void lay_hero(void)
{
	f.hero = true;
}

static void tag(struct tagged *t, const char *i, const char *fmt, va_list ap)
{
	t->icon = i;
	vsnprintf(t->text, SHORT_MAX, fmt, ap);
}

void lay_meta(const char *i, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	tag(&f.meta, i, fmt, ap);
	va_end(ap);
}

void lay_big(const char *value, const char *unit_text)
{
	snprintf(f.big, sizeof(f.big), "%s", value);
	snprintf(f.unit, sizeof(f.unit), "%s", unit_text);
}

void lay_aside(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(f.aside, SHORT_MAX, fmt, ap);
	va_end(ap);
}

void lay_chip(const char *i, const char *fmt, ...)
{
	va_list ap;

	if (f.chips >= LAY_CHIPS)
		return;
	va_start(ap, fmt);
	tag(&f.chip[f.chips++], i, fmt, ap);
	va_end(ap);
}

void lay_chip_end(const char *i, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	tag(&f.chip_end, i, fmt, ap);
	va_end(ap);
}

void lay_segments(unsigned sel, unsigned n, const char *const *labels)
{
	f.segs = n > LAY_SEGS ? LAY_SEGS : n;
	f.seg_sel = sel;
	for (unsigned i = 0; i < f.segs; i++)
		snprintf(f.seg[i], SHORT_MAX, "%s", labels[i]);
}

void lay_progress(unsigned percent, bool wavy)
{
	f.progress = percent > 100 ? 100 : percent;
	f.wavy = wavy;
}

void lay_list(unsigned sel, unsigned n, bool back)
{
	f.list = true;
	f.sel = sel;
	f.n = n;
	f.back = back;
}

void lay_ok(enum str_id action)
{
	f.ok = action;
}

void lay_options(unsigned sel, enum str_id a, enum str_id b)
{
	f.option_sel = sel ? 1 : 0;
	f.option[0] = a;
	f.option[1] = b;
}

void lay_msg(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	msg_until = esp_timer_get_time() + MSG_US;
}

static void set_font(lv_obj_t *o, const lv_font_t *font)
{
	if (lv_obj_get_style_text_font(o, 0) != font)
		lv_obj_set_style_text_font(o, font, 0);
}

// Title font: hero on main menu entries, headline otherwise; one step smaller if the text does not fit (fault
// texts) instead of being cut off. Smaller fonts keep the baseline of the headline.
static void fit_title(int32_t w)
{
	static const lv_font_t *const steps[] = { &font_hero, &font_headline, &font_title };
	const char *t = f.text[SL_TITLE];
	unsigned i = f.hero ? 0 : 1;

	while (i + 1 < sizeof(steps) / sizeof(steps[0]) && lv_text_get_width(t, strlen(t), steps[i], 0) > w)
		i++;
	if (lv_obj_get_style_text_font(txt[SL_TITLE], 0) != steps[i]) {
		set_font(txt[SL_TITLE], steps[i]);
		lv_obj_set_style_translate_y(txt[SL_TITLE], i == 2 ? 4 : 0, 0);
	}
}

static void apply_title(void)
{
	const struct role_col *rc = &roles[f.role];
	const lv_font_t *icon_font = f.hero ? &font_icon : &font_headline;
	int32_t x = 0, w = CONTENT_W;

	set_text(icon, f.icon ? f.icon : "");
	visible(icon, f.icon);
	if (f.icon) {
		text_colour(icon, rc->fg);
		set_font(icon, icon_font);
		x = lv_text_get_width(f.icon, strlen(f.icon), icon_font, 0) + 10;
	}
	if (lv_obj_get_x(txt[SL_TITLE]) != x)
		lv_obj_set_x(txt[SL_TITLE], x);
	if (lv_obj_get_style_width(txt[SL_TITLE], 0) != w - x)
		lv_obj_set_width(txt[SL_TITLE], w - x);
	text_colour(txt[SL_TITLE], f.role == ROLE_NORMAL ? COL_ON_SURFACE : rc->fg);
	fit_title(w - x);
	text_x = x;
	for (int i = 0; i < SL_COUNT; i++)
		set_text(txt[i], f.text[i]);
}

static void apply_tag(struct tag_obj *o, const struct tagged *t, uint32_t icon_colour)
{
	visible(o->box, t->text[0]);
	if (!t->text[0])
		return;
	set_text(o->icon, t->icon ? t->icon : "");
	visible(o->icon, t->icon);
	text_colour(o->icon, icon_colour);
	set_text(o->text, t->text);
}

// The last two characters (seconds) are a label of their own: a change of the seconds redraws and transfers only
// that part, not the whole value (digits are tabular, the split does not move them)
static void split_big(void)
{
	size_t n = strlen(f.big), k = n > 2 ? n - 2 : 0;
	char head[sizeof(f.big)];

	memcpy(head, f.big, k);
	head[k] = 0;
	set_text(big[0], head);
	set_text(big[1], f.big + k);
}

static void set_y(lv_obj_t *o, int32_t y)
{
	if (lv_obj_get_y(o) != y)
		lv_obj_set_y(o, y);
}

static void set_x(lv_obj_t *o, int32_t x)
{
	if (lv_obj_get_x(o) != x) {
		lv_obj_set_x(o, x);
		lv_obj_set_width(o, CONTENT_W - x);
	}
}

static int32_t flow_text(enum slot sl, int32_t y)
{
	if (!f.text[sl][0])
		return y;
	set_y(txt[sl], y);
	return y + lv_font_get_line_height(&font_body);
}

// Body, segments, detail and chips follow the title in this order, so related content stays together. Texts
// start at the text column of the title (right of its icon).
static void flow(void)
{
	const lv_font_t *tf = lv_obj_get_style_text_font(txt[SL_TITLE], 0);
	int32_t y = Y_TITLE + lv_font_get_line_height(tf) + GAP_TITLE;

	set_x(txt[SL_OVER], text_x);
	set_x(txt[SL_BODY], text_x);
	set_x(txt[SL_DETAIL], text_x);
	y = flow_text(SL_BODY, y);
	if (f.segs) {
		set_y(segs, y + GAP_ROW - GAP_TITLE);
		y += GAP_ROW - GAP_TITLE + ROW_H + 2 + GAP_ROW;
	}
	y = flow_text(SL_DETAIL, y);
	if (f.text[SL_BODY][0] || f.text[SL_DETAIL][0] || f.segs)
		y += GAP_ROW;
	else
		y += GAP_ROW - GAP_TITLE;
	set_y(chip_row, y);
	set_y(chip_end.box, y);
}

static void apply_segments(void)
{
	char buf[SHORT_MAX + 8];

	visible(segs, f.segs);
	for (unsigned i = 0; i < LAY_SEGS; i++) {
		bool on = (int)i == f.seg_sel;

		visible(seg[i], i < f.segs);
		if (i >= f.segs)
			continue;
		snprintf(buf, sizeof(buf), "%s%s", on ? ICON_CHECK "  " : "", f.seg[i]);
		set_text(seg_txt[i], buf);
		lv_obj_set_style_bg_opa(seg[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
		bg_colour(seg[i], roles[f.role].cont);
		text_colour(seg_txt[i], on ? COL_ON_SURFACE : COL_ON_SURFACE_VAR);
	}
}

static void apply_values(void)
{
	const struct role_col *rc = &roles[f.role];

	visible(big_row, f.big[0]);
	visible(txt[SL_BODY], !f.big[0]);
	visible(txt[SL_DETAIL], !f.big[0]);
	split_big();
	set_text(unit, f.unit);
	apply_tag(&meta, &f.meta, COL_ON_SURFACE_VAR);
	visible(aside, f.aside[0]);
	set_text(aside, f.aside);
	apply_segments();
	apply_tag(&chip_end, &f.chip_end, rc->fg);
	visible(chip_row, f.chips);
	for (unsigned i = 0; i < LAY_CHIPS; i++) {
		static const struct tagged none;

		apply_tag(&chip[i], i < f.chips ? &f.chip[i] : &none, rc->fg);
	}
}

// Page dots: one object drawn directly, the active dot elongated
static struct {
	unsigned sel, n;
	uint32_t colour;
} dots_shown;

static void dots_draw(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_draw_rect_dsc_t d;
	lv_area_t a, r;
	int32_t w = (dots_shown.n - 1) * (DOT + DOT_GAP) + DOT_ACTIVE, x;

	lv_obj_get_coords(lv_event_get_target(e), &a);
	x = (a.x1 + a.x2 + 1 - w) / 2;
	lv_draw_rect_dsc_init(&d);
	d.radius = LV_RADIUS_CIRCLE;
	for (unsigned i = 0; i < dots_shown.n; i++) {
		bool on = i == dots_shown.sel;

		d.bg_color = lv_color_hex(on ? dots_shown.colour : COL_OUTLINE_VAR);
		r.x1 = x;
		r.x2 = x + (on ? DOT_ACTIVE : DOT) - 1;
		r.y1 = (a.y1 + a.y2 + 1 - DOT) / 2;
		r.y2 = r.y1 + DOT - 1;
		lv_draw_rect(layer, &d, &r);
		x = r.x2 + 1 + DOT_GAP;
	}
}

static void dots_set(unsigned sel, unsigned n, uint32_t colour)
{
	if (sel == dots_shown.sel && n == dots_shown.n && colour == dots_shown.colour)
		return;
	dots_shown.sel = sel;
	dots_shown.n = n;
	dots_shown.colour = colour;
	lv_obj_invalidate(dots);
}

static void apply_progress(void)
{
	const struct role_col *rc = &roles[f.role];

	visible(wave, f.progress >= 0);
	if (f.progress >= 0)
		wave_set(wave, f.progress, rc->fg, rc->cont, f.wavy);
	visible(dots, f.list && f.n > 1);
	dots_set(f.sel, f.n, rc->fg);
}

// Filled button: selected option or the single action; outlined: the other option
static void button(int i, enum str_id label, bool filled, int32_t w, lv_align_t align)
{
	const struct role_col *rc = &roles[f.role];

	visible(btn[i], true);
	set_text(btn_txt[i], str(label));
	lv_obj_set_style_bg_opa(btn[i], filled ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
	bg_colour(btn[i], rc->fg);
	lv_obj_set_style_border_width(btn[i], filled ? 0 : 1, 0);
	text_colour(btn_txt[i], filled ? COL_ON_PRIMARY : COL_ON_SURFACE_VAR);
	if (lv_obj_get_style_width(btn[i], 0) != w)
		lv_obj_set_width(btn[i], w);
	lv_obj_align(btn[i], align, 0, 0);
}

static void apply_keys(void)
{
	bool snackbar = esp_timer_get_time() < msg_until;
	bool first = f.list && !f.sel, last = f.list && f.sel + 1 >= f.n;
	int32_t half = (CONTENT_W - BUTTON_GAP) / 2;

	visible(snack, snackbar);
	if (snackbar) {
		set_text(snack_txt, msg);
		visible(btn[0], false);
		visible(btn[1], false);
		visible(key_left, false);
		visible(key_right, false);
		return;
	}
	if (f.option_sel >= 0) {
		button(0, f.option[0], f.option_sel == 0, half, LV_ALIGN_LEFT_MID);
		button(1, f.option[1], f.option_sel == 1, half, LV_ALIGN_RIGHT_MID);
	} else {
		visible(btn[0], f.ok);
		visible(btn[1], false);
		if (f.ok)
			button(0, f.ok, true, LV_SIZE_CONTENT, LV_ALIGN_CENTER);
	}
	visible(key_left, f.list && f.option_sel < 0 && (!first || f.back));
	visible(key_right, f.list && f.option_sel < 0 && !last);
	if (first) {
		char b[24];

		snprintf(b, sizeof(b), ICON_LEFT "  %s", str(S_BACK));
		set_text(key_left, b);
	} else {
		set_text(key_left, ICON_LEFT);
	}
}

void lay_end(void)
{
	apply_title();
	flow();
	apply_values();
	apply_progress();
	apply_keys();
}

// ---- build ----

static lv_obj_t *box(lv_obj_t *parent)
{
	lv_obj_t *o = lv_obj_create(parent);

	lv_obj_remove_style_all(o);
	lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
	return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t colour)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
	lv_label_set_text(l, "");
	return l;
}

static lv_obj_t *line_label(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, int32_t y)
{
	lv_obj_t *l = label(parent, font, colour);

	lv_obj_set_width(l, CONTENT_W);
	lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
	lv_obj_set_pos(l, 0, y);
	return l;
}

static void flex_row(lv_obj_t *o, int32_t gap, lv_flex_align_t main)
{
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(o, main, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(o, gap, 0);
}

static void status_bar_build(lv_obj_t *scr)
{
	sb.clock = label(scr, &font_title, COL_ON_SURFACE);
	lv_obj_align(sb.clock, LV_ALIGN_TOP_LEFT, 0, 0);

	sb.wifi = label(scr, &font_title, COL_ON_SURFACE);
	lv_label_set_text(sb.wifi, ICON_WIFI);
	lv_obj_align(sb.wifi, LV_ALIGN_TOP_RIGHT, 0, 0);

	sb.tank = box(scr);
	lv_obj_set_size(sb.tank, TANK_W, TANK_H);
	lv_obj_set_style_border_width(sb.tank, 2, 0);
	lv_obj_set_style_border_color(sb.tank, lv_color_hex(COL_ON_SURFACE), 0);
	lv_obj_set_style_radius(sb.tank, 3, 0);
	lv_obj_set_style_pad_all(sb.tank, 2, 0);
	lv_obj_align(sb.tank, LV_ALIGN_TOP_RIGHT, -TANK_X, 0);
	lv_obj_add_flag(sb.tank, LV_OBJ_FLAG_HIDDEN);

	sb.tank_fill = box(sb.tank);
	lv_obj_set_size(sb.tank_fill, lv_pct(100), lv_pct(100));
	lv_obj_set_style_bg_color(sb.tank_fill, lv_color_hex(COL_PRIMARY), 0);
	lv_obj_set_style_bg_opa(sb.tank_fill, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(sb.tank_fill, 1, 0);
	lv_obj_add_flag(sb.tank_fill, LV_OBJ_FLAG_HIDDEN);

	sb.drop = box(sb.tank);
	lv_obj_set_size(sb.drop, DROP_W, DROP_H);
	lv_obj_align(sb.drop, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_user_data(sb.drop, (void *)(uintptr_t)COL_DIM);
	lv_obj_add_event_cb(sb.drop, drop_draw, LV_EVENT_DRAW_MAIN, NULL);

	sb.cass = box(scr);
	lv_obj_set_size(sb.cass, CASS_W, CASS_H);
	lv_obj_set_style_border_width(sb.cass, 2, 0);
	lv_obj_set_style_border_color(sb.cass, lv_color_hex(COL_ON_SURFACE), 0);
	lv_obj_set_style_radius(sb.cass, 3, 0);
	lv_obj_align(sb.cass, LV_ALIGN_TOP_RIGHT, -CASS_X, 0);
	lv_obj_add_flag(sb.cass, LV_OBJ_FLAG_HIDDEN);

	sb.cass_count = label(sb.cass, &font_small, COL_ON_SURFACE);
	lv_obj_align(sb.cass_count, LV_ALIGN_CENTER, 0, -1);

	// Indent between the two compartments, drawn over the bottom edge
	sb.cass_notch = box(scr);
	lv_obj_set_size(sb.cass_notch, NOTCH_W, NOTCH_H);
	lv_obj_set_style_bg_color(sb.cass_notch, lv_color_hex(COL_SURFACE), 0);
	lv_obj_set_style_bg_opa(sb.cass_notch, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(sb.cass_notch, 2, 0);
	lv_obj_set_style_border_side(sb.cass_notch, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT, 0);
	lv_obj_set_style_border_color(sb.cass_notch, lv_color_hex(COL_ON_SURFACE), 0);
	lv_obj_align(sb.cass_notch, LV_ALIGN_TOP_RIGHT, -(CASS_X + (CASS_W - NOTCH_W) / 2), CASS_H - NOTCH_H);
	lv_obj_add_flag(sb.cass_notch, LV_OBJ_FLAG_HIDDEN);
}


static void text_build(lv_obj_t *scr)
{
	txt[SL_OVER] = line_label(scr, &font_label, COL_ON_SURFACE_VAR, Y_OVER);
	txt[SL_TITLE] = line_label(scr, &font_headline, COL_ON_SURFACE, Y_TITLE);
	txt[SL_BODY] = line_label(scr, &font_body, COL_ON_SURFACE, 0);
	txt[SL_DETAIL] = line_label(scr, &font_body, COL_ON_SURFACE_VAR, 0);
	icon = label(scr, &font_headline, COL_PRIMARY);
	lv_obj_set_pos(icon, 0, Y_TITLE);

	big_row = box(scr);
	lv_obj_set_size(big_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	lv_obj_set_pos(big_row, 0, Y_BIG);
	lv_obj_set_flex_flow(big_row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(big_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
	big[0] = label(big_row, &font_display, COL_ON_SURFACE);
	big[1] = label(big_row, &font_display, COL_ON_SURFACE);
	unit = label(big_row, &font_body, COL_ON_SURFACE_VAR);
	lv_obj_set_style_margin_left(unit, 8, 0);
	// Line boxes are bottom aligned: move the unit onto the baseline of the large value
	lv_obj_set_style_translate_y(unit, font_body.base_line - font_display.base_line, 0);
	lv_obj_add_flag(big_row, LV_OBJ_FLAG_HIDDEN);
}

static void tag_build(struct tag_obj *t, lv_obj_t *parent, const lv_font_t *icon_font, uint32_t colour)
{
	t->box = box(parent);
	lv_obj_set_size(t->box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	flex_row(t->box, TAG_GAP, LV_FLEX_ALIGN_START);
	t->icon = label(t->box, icon_font, colour);
	t->text = label(t->box, &font_label, colour);
	lv_obj_add_flag(t->box, LV_OBJ_FLAG_HIDDEN);
}

static void tags_build(lv_obj_t *scr)
{
	tag_build(&meta, scr, &font_label, COL_ON_SURFACE_VAR);
	lv_obj_align(meta.box, LV_ALIGN_TOP_RIGHT, 0, Y_OVER);

	// Secondary value at the right end of the large value, on its baseline
	aside = label(scr, &font_label, COL_ON_SURFACE_VAR);
	lv_obj_align(aside, LV_ALIGN_TOP_RIGHT, 0,
		     Y_BIG + font_display.line_height - font_display.base_line - font_label.line_height +
		     font_label.base_line);
	lv_obj_add_flag(aside, LV_OBJ_FLAG_HIDDEN);

	chip_row = box(scr);
	lv_obj_set_size(chip_row, CONTENT_W, ROW_H);
	lv_obj_set_pos(chip_row, 0, 0);
	flex_row(chip_row, 8, LV_FLEX_ALIGN_START);
	for (int i = 0; i <= LAY_CHIPS; i++) {
		struct tag_obj *t = i < LAY_CHIPS ? &chip[i] : &chip_end;

		tag_build(t, i < LAY_CHIPS ? chip_row : scr, &font_body, COL_ON_SURFACE_VAR);
		lv_obj_set_height(t->box, ROW_H);
		lv_obj_set_style_border_width(t->box, 1, 0);
		lv_obj_set_style_border_color(t->box, lv_color_hex(COL_OUTLINE_VAR), 0);
		lv_obj_set_style_radius(t->box, 8, 0);
		lv_obj_set_style_pad_hor(t->box, 8, 0);
	}
	// Separate from the properties at the left: right aligned on the chip row
	lv_obj_align(chip_end.box, LV_ALIGN_TOP_RIGHT, 0, 0);

	segs = box(scr);
	lv_obj_set_size(segs, CONTENT_W, ROW_H + 2);
	lv_obj_set_style_border_width(segs, 1, 0);
	lv_obj_set_style_border_color(segs, lv_color_hex(COL_OUTLINE), 0);
	lv_obj_set_style_radius(segs, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_pad_all(segs, 2, 0);
	lv_obj_set_flex_flow(segs, LV_FLEX_FLOW_ROW);
	for (int i = 0; i < LAY_SEGS; i++) {
		seg[i] = box(segs);
		lv_obj_set_height(seg[i], lv_pct(100));
		lv_obj_set_flex_grow(seg[i], 1);
		lv_obj_set_style_radius(seg[i], LV_RADIUS_CIRCLE, 0);
		seg_txt[i] = label(seg[i], &font_label, COL_ON_SURFACE_VAR);
		lv_obj_center(seg_txt[i]);
	}
	lv_obj_add_flag(segs, LV_OBJ_FLAG_HIDDEN);
	lv_obj_add_flag(chip_row, LV_OBJ_FLAG_HIDDEN);
}

static void progress_build(lv_obj_t *scr)
{
	wave = wave_create(scr);
	lv_obj_set_width(wave, CONTENT_W);
	lv_obj_set_pos(wave, 0, Y_WAVE);
	lv_obj_add_flag(wave, LV_OBJ_FLAG_HIDDEN);

	dots = box(scr);
	lv_obj_set_size(dots, CONTENT_W, DOTS_H);
	lv_obj_set_pos(dots, 0, Y_DOTS);
	lv_obj_add_event_cb(dots, dots_draw, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_add_flag(dots, LV_OBJ_FLAG_HIDDEN);
}

static void keybar_build(lv_obj_t *scr)
{
	keybar = box(scr);
	lv_obj_set_size(keybar, CONTENT_W, KEYBAR_H);
	lv_obj_align(keybar, LV_ALIGN_BOTTOM_MID, 0, 0);

	key_left = label(keybar, &font_title, COL_ON_SURFACE_VAR);
	lv_obj_align(key_left, LV_ALIGN_LEFT_MID, 0, 0);
	key_right = label(keybar, &font_title, COL_ON_SURFACE_VAR);
	lv_label_set_text(key_right, ICON_RIGHT);
	lv_obj_align(key_right, LV_ALIGN_RIGHT_MID, 0, 0);

	for (int i = 0; i < 2; i++) {
		btn[i] = box(keybar);
		lv_obj_set_size(btn[i], LV_SIZE_CONTENT, KEYBAR_H);
		lv_obj_set_style_min_width(btn[i], 112, 0);
		lv_obj_set_style_radius(btn[i], LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_border_color(btn[i], lv_color_hex(COL_OUTLINE), 0);
		lv_obj_set_style_pad_hor(btn[i], 24, 0);
		btn_txt[i] = label(btn[i], &font_title, COL_ON_PRIMARY);
		lv_obj_center(btn_txt[i]);
		lv_obj_add_flag(btn[i], LV_OBJ_FLAG_HIDDEN);
	}

	snack = box(keybar);
	lv_obj_set_size(snack, lv_pct(100), lv_pct(100));
	lv_obj_set_style_radius(snack, 6, 0);
	lv_obj_set_style_bg_opa(snack, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(snack, lv_color_hex(COL_INVERSE), 0);
	lv_obj_set_style_pad_hor(snack, 12, 0);
	snack_txt = label(snack, &font_body, COL_ON_INVERSE);
	lv_obj_set_width(snack_txt, lv_pct(100));
	lv_label_set_long_mode(snack_txt, LV_LABEL_LONG_DOT);
	lv_obj_align(snack_txt, LV_ALIGN_LEFT_MID, 0, 0);
	lv_obj_add_flag(snack, LV_OBJ_FLAG_HIDDEN);
}

void lay_build(void)
{
	lv_obj_t *scr = lv_screen_active();

	lv_obj_set_style_bg_color(scr, lv_color_hex(COL_SURFACE), 0);
	lv_obj_set_style_text_color(scr, lv_color_hex(COL_ON_SURFACE), 0);
	lv_obj_set_style_pad_top(scr, PAD_TOP, 0);
	lv_obj_set_style_pad_bottom(scr, PAD_BOTTOM, 0);
	lv_obj_set_style_pad_left(scr, PAD_LEFT, 0);
	lv_obj_set_style_pad_right(scr, PAD_RIGHT, 0);
	lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

	status_bar_build(scr);
	text_build(scr);
	tags_build(scr);
	progress_build(scr);
	keybar_build(scr);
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
	lv_obj_set_style_text_font(l, &font_label, 0);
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
	snprintf(buf, len, "%02d:%02d", tm.tm_hour, tm.tm_min);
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

void cycle_chips(const struct cycle_sel *sel)
{
	char buf[16];
	uint8_t t = cycle_max_temp(sel);

	fmt_duration(buf, sizeof(buf), cycle_duration_s(sel));
	lay_chip(ICON_CLOCK, "%s", buf);
	if (t)
		lay_chip(ICON_TEMP, str(S_TEMP_C), t);
	else
		lay_chip(ICON_TEMP, "%s", str(S_NO_HEATING));
	if (fmt_ready(buf, sizeof(buf), cycle_duration_s(sel)))
		lay_chip_end(ICON_FINISH, "%s", buf);
}
