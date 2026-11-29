#include <stdlib.h>
#include <string.h>

#include "fonts.h"

struct tab_font {
	lv_font_t font;
	lv_font_fmt_txt_dsc_t dsc;
	lv_font_fmt_txt_kern_classes_t kern;
};

static struct tab_font tab14, tab20, tab28;

const lv_font_t *font_14 = &lv_font_montserrat_14;
const lv_font_t *font_20 = &lv_font_montserrat_20;
const lv_font_t *font_28 = &lv_font_montserrat_28;

static uint32_t glyph_count(const lv_font_fmt_txt_dsc_t *d)
{
	uint32_t n = 0;

	for (unsigned i = 0; i < d->cmap_num; i++) {
		const lv_font_fmt_txt_cmap_t *c = &d->cmaps[i];
		uint32_t end = c->glyph_id_start + (c->unicode_list ? c->list_length : c->range_length);

		if (end > n)
			n = end;
	}
	return n;
}

// Digits are in one format-0-tiny range in the built-in fonts
static bool digit_ids(const lv_font_fmt_txt_dsc_t *d, uint32_t id[10])
{
	for (unsigned i = 0; i < d->cmap_num; i++) {
		const lv_font_fmt_txt_cmap_t *c = &d->cmaps[i];

		if (c->type == LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY && c->range_start <= '0' &&
		    c->range_start + c->range_length > '9') {
			for (unsigned k = 0; k < 10; k++)
				id[k] = c->glyph_id_start + '0' + k - c->range_start;
			return true;
		}
	}
	return false;
}

static uint8_t *unkerned(const uint8_t *map, uint32_t n, const uint32_t id[10])
{
	uint8_t *m = malloc(n);

	if (!m)
		return NULL;
	memcpy(m, map, n);
	for (unsigned k = 0; k < 10; k++)
		m[id[k]] = 0;
	return m;
}

static const lv_font_t *tabular(const lv_font_t *src, struct tab_font *t)
{
	const lv_font_fmt_txt_dsc_t *d = src->dsc;
	uint32_t n = glyph_count(d), id[10], adv = 0;
	lv_font_fmt_txt_glyph_dsc_t *g;

	if (!digit_ids(d, id) || (d->kern_dsc && !d->kern_classes))
		return src;
	g = malloc(n * sizeof(*g));
	if (!g)
		return src;
	memcpy(g, d->glyph_dsc, n * sizeof(*g));
	for (unsigned k = 0; k < 10; k++)
		if (g[id[k]].adv_w > adv)
			adv = g[id[k]].adv_w;
	for (unsigned k = 0; k < 10; k++) {
		g[id[k]].ofs_x += (adv - g[id[k]].adv_w + 16) / 32;
		g[id[k]].adv_w = adv;
	}
	t->dsc = *d;
	t->dsc.glyph_dsc = g;
	if (d->kern_dsc) {
		t->kern = *(const lv_font_fmt_txt_kern_classes_t *)d->kern_dsc;
		t->kern.left_class_mapping = unkerned(t->kern.left_class_mapping, n, id);
		t->kern.right_class_mapping = unkerned(t->kern.right_class_mapping, n, id);
		if (!t->kern.left_class_mapping || !t->kern.right_class_mapping)
			return src;
		t->dsc.kern_dsc = &t->kern;
	}
	t->font = *src;
	t->font.dsc = &t->dsc;
	return &t->font;
}

void fonts_init(void)
{
	font_14 = tabular(&lv_font_montserrat_14, &tab14);
	font_20 = tabular(&lv_font_montserrat_20, &tab20);
	font_28 = tabular(&lv_font_montserrat_28, &tab28);
}
