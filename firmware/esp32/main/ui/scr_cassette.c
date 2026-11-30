// Cassette: type and count, rewind with confirmation
#include "input.h"
#include "layout.h"
#include "screen.h"

static uint8_t sel;		// confirmation: 0 rewind, 1 cancel
static bool confirm;

static bool reading(void)
{
	uint8_t t = ui_cmd_pending();

	return t == CMD_CART_READ || t == CMD_CART_REWIND;
}

static void enter(void)
{
	confirm = false;
	ui_cmd_type(CMD_CART_READ);
}

static void ask(void)
{
	confirm = true;
	sel = 0;
}

static void key(uint8_t key, const struct app_state *s)
{
	uint8_t none = 0;
	int o;

	if (confirm) {
		o = option_key(&sel, key);
		if (o >= 0)
			confirm = false;
		if (o == 0)
			ui_cmd_type(CMD_CART_REWIND);
		return;
	}
	if (list_step(&none, key, 1) || key != KEY_OK)
		return;
	if (reading())
		lay_msg("%s", str(S_BUSY));
	else if (!s->cart_valid || !s->cart.present)
		lay_msg("%s", str(S_CART_NONE));
	else if (!s->cart.full)
		lay_msg("%s", str(S_CART_UNKNOWN_TYPE));
	else
		ask();
}

void cart_summary(enum slot sl, const struct app_state *s)
{
	const struct cart_info *ci = &s->cart;

	if (reading())
		lay_str(sl, S_CART_READING);
	else if (!s->cart_valid)
		lay_str(sl, S_CART_NOT_READ);
	else if (!ci->present)
		lay_str(sl, S_CART_NONE);
	else if (ci->full)
		lay_text(sl, str(S_CART_COUNT_FULL), ci->name, ci->count, ci->full);
	else
		lay_text(sl, str(S_CART_COUNT), ci->name[0] ? ci->name : str(S_CART_UNKNOWN), ci->count);
}

static void render(const struct app_state *s)
{
	lay_str(SL_TITLE, S_CASSETTE);
	cart_summary(SL_BODY, s);
	if (confirm) {
		lay_role(ROLE_WARN);
		lay_text(SL_DETAIL, str(S_CART_REWIND_CONFIRM), s->cart.full);
		lay_options(sel, S_ACT_REWIND, S_ACT_CANCEL);
		return;
	}
	lay_list(0, 1, true);
	lay_ok(S_ACT_REWIND);
}

const struct screen scr_cassette = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
