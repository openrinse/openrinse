// Start without or with an empty cassette: confirm or cancel
#include "input.h"
#include "layout.h"
#include "screen.h"

static struct cycle_sel pending;
static uint8_t sel;		// 0 start, 1 cancel

void scr_empty_set(const struct cycle_sel *sel)
{
	pending = *sel;
}

static void enter(void)
{
	sel = 0;
}

static void key(uint8_t key, const struct app_state *s)
{
	int o = option_key(&sel, key);

	if (o >= 0)
		nav_pop();
	if (o == 0)
		start_cycle_now(&pending);
}

static void render(const struct app_state *s)
{
	bool none = s->cart_valid && !s->cart.present;
	bool empty = s->cart_valid && s->cart.present && !s->cart.count;

	lay_role(ROLE_WARN);
	lay_icon(ICON_WARN);
	lay_str(SL_TITLE, none ? S_CART_NONE : empty ? S_CART_EMPTY : S_CART_CHANGED);
	lay_text(SL_BODY, str(S_START_ANYWAY), cycle_title(&pending));
	if (none || empty)
		lay_str(SL_DETAIL, S_CART_INSERT);
	lay_options(sel, S_ACT_START, S_ACT_CANCEL);
}

const struct screen scr_empty = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
