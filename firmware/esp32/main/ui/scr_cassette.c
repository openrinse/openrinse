// Cassette rewind or reservoir counter reset: confirmation
#include "input.h"
#include "layout.h"
#include "screen.h"

static uint8_t sel;		// 0 rewind, 1 cancel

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
		ui_cmd_type(CMD_CART_REWIND);
}

void cart_summary(enum slot sl, const struct app_state *s)
{
	const struct cart_info *ci = &s->cart;

	if (s->reservoir && s->reservoir_full)
		lay_text(sl, str(S_RESERVOIR_COUNT_FULL), s->reservoir_left, s->reservoir_full);
	else if (s->reservoir)
		lay_text(sl, str(S_RESERVOIR_COUNT), s->reservoir_left);
	else if (ui_cmd_pending() == CMD_CART_REWIND)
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
	lay_role(ROLE_WARN);
	lay_str(SL_TITLE, s->reservoir ? S_RESERVOIR : S_CASSETTE);
	cart_summary(SL_BODY, s);
	if (s->reservoir)
		lay_text(SL_DETAIL, str(S_RESERVOIR_RESET_CONFIRM), s->reservoir_full);
	else
		lay_text(SL_DETAIL, str(S_CART_REWIND_CONFIRM), s->cart.full);
	lay_options(sel, s->reservoir ? S_ACT_RESET : S_ACT_REWIND, S_ACT_CANCEL);
}

const struct screen scr_cassette = {
	.enter = enter,
	.key = key,
	.render = render,
	.standby = true,
	.door_release = true,
};
