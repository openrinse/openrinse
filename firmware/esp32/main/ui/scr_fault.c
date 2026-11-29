// Latched STM32 fault in idle: code, text, action; acknowledge, or drain after an interrupted cycle
#include "input.h"
#include "layout.h"
#include "screen.h"
#include "sound.h"

static void track(const struct app_state *s)
{
	static uint8_t seen;

	if (!s->link.status_valid)
		return;
	if (s->link.st.fault && s->link.st.fault != seen)
		sound_alert();
	seen = s->link.st.fault;
	if (!s->link.st.fault)
		app_fault_ack(0);
}

static bool active(const struct app_state *s)
{
	const struct link_status *st = &s->link.st;

	return st->state == LINK_ST_IDLE && st->fault && st->fault != s->fault_acked;
}

static void key(uint8_t key, const struct app_state *s)
{
	if (key != KEY_OK)
		return;
	app_fault_ack(s->link.st.fault);
	if (s->link.st.fault == LINK_FAULT_INTERRUPTED)
		ui_cmd_type(CMD_DRAIN);
}

static void render(const struct app_state *s)
{
	uint8_t code = s->link.st.fault;

	lay_colour(COL_FAULT);
	lay_text(LINE_MAIN, str(S_FAULT_CODE), code);
	lay_str(LINE_SUB, str_fault(code));
	if (str_fault_action(code) != S_NONE)
		lay_str(LINE_DETAIL, str_fault_action(code));
	lay_str(LINE_HINT, code == LINK_FAULT_INTERRUPTED ? S_HINT_DRAIN : S_HINT_ACK);
}

const struct screen scr_fault = {
	.key = key,
	.render = render,
	.active = active,
	.track = track,
	.door_release = true,
};
