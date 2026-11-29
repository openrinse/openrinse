// Cassette: type and count, rewind with confirmation
#include "input.h"
#include "layout.h"
#include "screen.h"

enum item { CAS_REWIND, CAS_BACK, CAS_ITEMS };

static uint8_t sel;
static bool confirm;

static bool reading(void)
{
	uint8_t t = ui_cmd_pending();

	return t == CMD_CART_READ || t == CMD_CART_REWIND;
}

static void enter(void)
{
	sel = CAS_REWIND;
	confirm = false;
	ui_cmd_type(CMD_CART_READ);
}

static void key(uint8_t key, const struct app_state *s)
{
	if (confirm) {
		confirm = false;
		if (key == KEY_OK)
			ui_cmd_type(CMD_CART_REWIND);
		return;
	}
	if (key != KEY_OK)
		sel = step_sel(sel, key, CAS_ITEMS);
	else if (sel == CAS_BACK)
		nav_pop();
	else if (reading())
		lay_msg("%s", str(S_BUSY));
	else if (!s->cart_valid || !s->cart.present)
		lay_msg("%s", str(S_CART_NONE));
	else if (!s->cart.full)
		lay_msg("%s", str(S_CART_UNKNOWN_TYPE));
	else
		confirm = true;
}

static void render(const struct app_state *s)
{
	const struct cart_info *ci = &s->cart;

	lay_str(LINE_MAIN, S_CASSETTE);
	if (reading())
		lay_str(LINE_SUB, S_CART_READING);
	else if (!s->cart_valid)
		lay_str(LINE_SUB, S_CART_NOT_READ);
	else if (!ci->present)
		lay_str(LINE_SUB, S_CART_NONE);
	else if (ci->full)
		lay_text(LINE_SUB, str(S_CART_COUNT_FULL), ci->name, ci->count, ci->full);
	else
		lay_text(LINE_SUB, str(S_CART_COUNT), ci->name[0] ? ci->name : str(S_CART_UNKNOWN), ci->count);
	if (confirm) {
		lay_text(LINE_DETAIL, str(S_CART_REWIND_CONFIRM), ci->full);
		lay_str(LINE_HINT, S_HINT_CANCEL_CONFIRM);
	} else {
		lay_str(LINE_DETAIL, sel == CAS_REWIND ? S_CART_SEL_REWIND : S_CART_SEL_BACK);
		lay_str(LINE_HINT, S_HINT_SELECT_CONFIRM);
	}
}

const struct screen scr_cassette = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
