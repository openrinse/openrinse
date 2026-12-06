#include <math.h>
#include <stdlib.h>

#include "wave.h"

// Geometry in px; Material 3 wavy indicator proportions scaled to the panel
#define STROKE		6
#define AMPLITUDE	3.0f
#define WAVELENGTH	40
#define SPEED		30		// px/s; crests travel towards 0 % as in Compose
#define FRAME_MS	33		// about 1 px per frame at SPEED
#define GAP		6
#define STOP		4
#define TRANSITION_MS	500
// Flat at the end (Compose: progress >= 95 %). Compose is also flat up to 10 %, which is 20 min or more of a
// cycle here; instead the amplitude grows with the active length up to one wavelength.
#define WAVY_MAX	(WAVE_MAX * 95 / 100)
// Larger changes ease over TRANSITION_MS
#define JUMP		(WAVE_MAX / 10)
#define MOVE_MIN_PX	0.125f		// flat stroke: head movement that is redrawn
// Cap windows: round caps and the stroke next to them, rendered per frame
#define WIN_MAX		(4 * STROKE)

// The stroke is an A8 coverage mask. The wave is periodic, so one strip of width + one wavelength is rendered
// per amplitude and drawn shifted by the phase; only the two cap windows are rendered every frame.
struct mask {
	uint8_t *px;
	int32_t w;
	lv_image_dsc_t img;
};

struct wave {
	uint16_t target;
	float value, from;		// shown, start of the move to target
	uint32_t move_start, move_ms;
	bool eased, snap;
	float drawn_head;		// px, at the last draw
	bool drawn_full;
	bool wavy, strip_dirty;
	uint32_t active, track;
	float blend;			// 0 flat .. 1 full amplitude
	float strip_amp;
	int32_t phase;			// px, 0..WAVELENGTH-1
	uint32_t tick_ms;
	int32_t width;
	struct mask strip, win[2];
	uint8_t win_px[2][WIN_MAX * WAVE_HEIGHT];
	lv_timer_t *timer;
};

static struct wave *data(lv_obj_t *o)
{
	return lv_obj_get_user_data(o);
}

static float ease(float t)
{
	return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;
}

static float head(const struct wave *w)
{
	return STROKE / 2.0f + (w->width - STROKE) * w->value / WAVE_MAX;
}

static float amplitude(const struct wave *w)
{
	float len = head(w) - STROKE / 2.0f;

	return AMPLITUDE * ease(w->blend) * (len < WAVELENGTH ? len / WAVELENGTH : 1);
}

static void mask_image(struct mask *m, int32_t w)
{
	m->w = w;
	m->img.header.magic = LV_IMAGE_HEADER_MAGIC;
	m->img.header.cf = LV_COLOR_FORMAT_A8;
	m->img.header.w = w;
	m->img.header.h = WAVE_HEIGHT;
	m->img.header.stride = w;
	m->img.data_size = (uint32_t)w * WAVE_HEIGHT;
	m->img.data = m->px;
}

// Coverage of columns [c0, c1) of the stroke of width STROKE along y = mid + amp * sin(k (x + phase)) from xs to
// xe with round caps (xs > xe: infinite stroke), x relative to the left edge of the object, column c0 at mask
// column 0. Distance to the curve: vertical distance times cos(slope angle), adequate for the small slopes here.
static void render(struct mask *m, int32_t c0, int32_t c1, float xs, float xe, float amp, int32_t phase)
{
	const float k = 2 * (float)M_PI / WAVELENGTH, r = STROKE / 2.0f, mid = WAVE_HEIGHT / 2.0f;
	bool capped = xs <= xe;

	lv_memzero(m->px, (size_t)m->w * WAVE_HEIGHT);
	for (int32_t c = c0; c < c1; c++) {
		float px = c + 0.5f, cx = !capped ? px : px < xs ? xs : px > xe ? xe : px;
		float a = k * (cx + phase);
		float yc = mid + amp * sinf(a), s = amp * k * cosf(a);
		float norm = 1 / sqrtf(1 + s * s);
		bool cap = cx != px;

		for (int32_t row = 0; row < WAVE_HEIGHT; row++) {
			float dy = row + 0.5f - yc;
			float d = cap ? sqrtf((px - cx) * (px - cx) + dy * dy) : fabsf(dy) * norm;
			float cov = r + 0.5f - d;

			if (cov > 0)
				m->px[row * m->w + c - c0] = cov >= 1 ? 255 : (uint8_t)(cov * 255);
		}
	}
}

static void rect(lv_layer_t *layer, uint32_t colour, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
	lv_draw_rect_dsc_t d;
	lv_area_t a = { x1, y1, x2, y2 };

	if (x2 < x1)
		return;
	lv_draw_rect_dsc_init(&d);
	d.bg_color = lv_color_hex(colour);
	d.radius = LV_RADIUS_CIRCLE;
	lv_draw_rect(layer, &d, &a);
}

// Draws mask m with its column 0 at x, limited to columns [cx1, cx2]
static void blit(lv_layer_t *layer, struct mask *m, uint32_t colour, int32_t x, int32_t y, int32_t cx1, int32_t cx2)
{
	lv_area_t clip = { cx1, y, cx2, y + WAVE_HEIGHT - 1 }, saved = layer->_clip_area;
	lv_area_t area = { x, y, x + m->w - 1, y + WAVE_HEIGHT - 1 };
	lv_draw_image_dsc_t d;

	clip.x1 = LV_MAX(clip.x1, saved.x1);
	clip.y1 = LV_MAX(clip.y1, saved.y1);
	clip.x2 = LV_MIN(clip.x2, saved.x2);
	clip.y2 = LV_MIN(clip.y2, saved.y2);
	if (clip.x2 < clip.x1 || clip.y2 < clip.y1)
		return;
	layer->_clip_area = clip;
	lv_draw_image_dsc_init(&d);
	d.src = &m->img;
	d.recolor = lv_color_hex(colour);
	d.recolor_opa = LV_OPA_COVER;
	lv_draw_image(layer, &d, &area);
	layer->_clip_area = saved;
}

static void draw_active(struct wave *w, lv_layer_t *layer, const lv_area_t *a)
{
	float r = STROKE / 2.0f, xs = r, xe = head(w), amp = amplitude(w);
	int32_t ws = (int32_t)ceilf(xs + r + 1), we = (int32_t)floorf(xe - r - 1);
	int32_t end = (int32_t)ceilf(xe + r + 1);

	if (end > w->width)
		end = w->width;
	if (we - ws < 1)
		ws = we = end;
	if (ws > WIN_MAX || end - we > WIN_MAX)
		return;
	if (w->strip.px && (w->strip_dirty || w->strip_amp != amp)) {
		render(&w->strip, 0, w->strip.w, 1, 0, amp, 0);
		w->strip_amp = amp;
		w->strip_dirty = false;
	}
	render(&w->win[0], 0, ws, xs, xe, amp, w->phase);
	blit(layer, &w->win[0], w->active, a->x1, a->y1, a->x1, a->x1 + ws - 1);
	if (we > ws) {
		render(&w->win[1], we, end, xs, xe, amp, w->phase);
		blit(layer, &w->win[1], w->active, a->x1 + we, a->y1, a->x1 + we, a->x1 + end - 1);
		if (w->strip.px)
			blit(layer, &w->strip, w->active, a->x1 - w->phase, a->y1, a->x1 + ws, a->x1 + we - 1);
	}
}

static void draw(lv_event_t *e)
{
	lv_obj_t *o = lv_event_get_target(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	struct wave *w = data(o);
	lv_area_t a;
	int32_t y;

	lv_obj_get_coords(o, &a);
	if (lv_area_get_width(&a) != w->width) {
		w->width = lv_area_get_width(&a);
		free(w->strip.px);
		w->strip.px = malloc((size_t)(w->width + WAVELENGTH) * WAVE_HEIGHT);
		mask_image(&w->strip, w->strip.px ? w->width + WAVELENGTH : 0);
		w->strip_dirty = true;
	}
	y = a.y1 + (WAVE_HEIGHT - STROKE) / 2;
	w->drawn_head = head(w);
	w->drawn_full = w->value >= WAVE_MAX;
	if (w->value < WAVE_MAX) {
		int32_t ts = w->value > 0 ? (int32_t)(head(w) + STROKE / 2.0f + GAP) : 0;

		rect(layer, w->track, a.x1 + ts, y, a.x2, y + STROKE - 1);
		rect(layer, w->active, a.x2 - (STROKE + STOP) / 2 + 1, y + (STROKE - STOP) / 2,
		     a.x2 - (STROKE - STOP) / 2, y + (STROKE + STOP) / 2 - 1);
	}
	if (w->value > 0)
		draw_active(w, layer, &a);
}

// Columns [x1, x2] relative to the object
static void invalidate_cols(lv_obj_t *o, float x1, float x2)
{
	lv_area_t a;

	lv_obj_get_coords(o, &a);
	a.x2 = a.x1 + (int32_t)ceilf(x2);
	a.x1 += (int32_t)floorf(x1);
	lv_obj_invalidate_area(o, &a);
}

// Full stroke: the track and stop dot go. The active part changes while the wave moves; a moving flat stroke
// changes at its head and the track start only
static void invalidate_moved(lv_obj_t *o, struct wave *w, bool wave_moved)
{
	float h = head(w), lo = fminf(h, w->drawn_head), hi = fmaxf(h, w->drawn_head);

	if ((w->value >= WAVE_MAX) != w->drawn_full)
		lv_obj_invalidate(o);
	else if (wave_moved)
		invalidate_cols(o, 0, hi + STROKE / 2.0f + 1);
	else if (hi - lo >= MOVE_MIN_PX)
		invalidate_cols(o, lo - STROKE / 2.0f - 1, hi + STROKE / 2.0f + GAP + 2);
}

static void follow(struct wave *w, uint32_t now)
{
	float t = w->move_ms ? (float)(now - w->move_start) / w->move_ms : 1;

	w->value = t >= 1 ? w->target : w->from + (w->target - w->from) * (w->eased ? ease(t) : t);
}

static void frame(lv_timer_t *t)
{
	lv_obj_t *o = lv_timer_get_user_data(t);
	struct wave *w = data(o);
	uint32_t now = lv_tick_get(), dt = now - w->tick_ms;
	float blend_target;
	int32_t phase = (int32_t)((uint64_t)now * SPEED / 1000 % WAVELENGTH);
	bool wave_moved = false;

	w->tick_ms = now;
	if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
		w->snap = true;
		return;
	}
	if (w->value != w->target)
		follow(w, now);
	if (w->value <= 0) {
		invalidate_moved(o, w, false);
		return;
	}
	if (dt > 500)
		dt = 0;
	blend_target = w->wavy && w->value < WAVY_MAX ? 1 : 0;
	if (w->blend != blend_target) {
		float step = (float)dt / TRANSITION_MS;

		w->blend = blend_target > w->blend ? fminf(blend_target, w->blend + step) :
						     fmaxf(blend_target, w->blend - step);
		wave_moved = true;
	}
	if (w->blend > 0 && phase != w->phase) {
		w->phase = phase;
		wave_moved = true;
	}
	invalidate_moved(o, w, wave_moved);
}

static void deleted(lv_event_t *e)
{
	struct wave *w = data(lv_event_get_target(e));

	lv_timer_delete(w->timer);
	free(w->strip.px);
	lv_free(w);
}

lv_obj_t *wave_create(lv_obj_t *parent)
{
	lv_obj_t *o = lv_obj_create(parent);
	struct wave *w = lv_malloc_zeroed(sizeof(*w));

	lv_obj_remove_style_all(o);
	lv_obj_set_height(o, WAVE_HEIGHT);
	lv_obj_set_user_data(o, w);
	lv_obj_add_event_cb(o, draw, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_add_event_cb(o, deleted, LV_EVENT_DELETE, NULL);
	for (int i = 0; i < 2; i++) {
		w->win[i].px = w->win_px[i];
		mask_image(&w->win[i], WIN_MAX);
	}
	w->snap = true;
	w->timer = lv_timer_create(frame, FRAME_MS, o);
	return o;
}

void wave_set(lv_obj_t *o, unsigned value, uint32_t active, uint32_t track, bool wavy)
{
	struct wave *w = data(o);

	if (value > WAVE_MAX)
		value = WAVE_MAX;
	if (w->snap) {
		w->snap = false;
		w->value = w->target = (uint16_t)value;
		w->move_ms = 0;
		lv_obj_invalidate(o);
	} else if (value != w->target) {
		w->from = w->value;
		w->target = (uint16_t)value;
		w->move_start = lv_tick_get();
		w->eased = fabsf((float)value - w->value) > JUMP;
		w->move_ms = w->eased ? TRANSITION_MS : WAVE_FOLLOW_MS;
	}
	if (w->active == active && w->track == track && w->wavy == wavy)
		return;
	w->active = active;
	w->track = track;
	w->wavy = wavy;
	lv_obj_invalidate(o);
}
