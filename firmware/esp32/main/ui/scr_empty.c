// Start with an empty cassette: confirm or cancel
#include "input.h"
#include "layout.h"
#include "screen.h"

static struct cycle_sel pending;

void scr_empty_set(const struct cycle_sel *sel)
{
	pending = *sel;
}

static void key(uint8_t key, const struct app_state *s)
{
	nav_pop();
	if (key == KEY_OK)
		start_cycle_now(&pending);
}

static void render(const struct app_state *s)
{
	bool empty = s->cart_valid && s->cart.present && !s->cart.count;

	lay_str(LINE_MAIN, empty ? S_CART_EMPTY : S_CART_CHANGED);
	lay_text(LINE_SUB, str(S_START_ANYWAY), cycle_title(&pending));
	if (empty)
		lay_str(LINE_DETAIL, S_CART_INSERT);
	lay_str(LINE_HINT, S_HINT_CANCEL_START);
}

const struct screen scr_empty = {
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
