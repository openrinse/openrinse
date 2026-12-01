// Latched STM32 fault in idle: code, text, action; acknowledge, or drain after an interrupted cycle. A power loss in a
// cycle shows as INTERRUPTED.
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
		sound_melody(MELODY_FAULT);
	seen = s->link.st.fault;
	if (!s->link.st.fault)
		app_fault_ack(0);
}

static bool active(const struct app_state *s)
{
	const struct link_status *st = &s->link.st;

	return st->state == LINK_ST_IDLE &&
	       ((st->fault && st->fault != s->fault_acked) || (!st->fault && s->link.power_lost));
}

static uint8_t code_of(const struct app_state *s)
{
	return s->link.st.fault ? s->link.st.fault : LINK_FAULT_INTERRUPTED;
}

static void key(uint8_t key, const struct app_state *s)
{
	if (key != KEY_OK)
		return;
	if (s->link.st.fault)
		app_fault_ack(s->link.st.fault);
	else
		linkm_power_lost_clear();
	if (code_of(s) == LINK_FAULT_INTERRUPTED)
		ui_cmd_type(CMD_DRAIN);
}

static void render(const struct app_state *s)
{
	uint8_t code = code_of(s);

	lay_role(ROLE_ERROR);
	lay_icon(ICON_ERROR);
	lay_text(SL_OVER, str(S_FAULT_CODE), code);
	lay_str(SL_TITLE, str_fault(code));
	if (str_fault_action(code) != S_NONE)
		lay_str(SL_BODY, str_fault_action(code));
	lay_ok(code == LINK_FAULT_INTERRUPTED ? S_ACT_DRAIN : S_ACT_OK);
}

const struct screen scr_fault = {
	.key = key,
	.render = render,
	.active = active,
	.track = track,
	.door_release = true,
};
