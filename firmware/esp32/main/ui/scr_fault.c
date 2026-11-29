// Latched STM32 fault in idle: code, text, action; acknowledge, or drain after an interrupted cycle
#include <stddef.h>

#include "input.h"
#include "layout.h"
#include "screen.h"
#include "sound.h"

struct fault_text {
	uint8_t code;
	enum str_id text;
	enum str_id action;
};

static const struct fault_text faults[] = {
	{ LINK_FAULT_NTC_OPEN,		S_FAULT_NTC_OPEN,	S_FAULT_NTC_OPEN_ACTION },
	{ LINK_FAULT_NTC_SHORT,		S_FAULT_NTC_SHORT,	S_FAULT_NTC_SHORT_ACTION },
	{ LINK_FAULT_NTC_RANGE,		S_FAULT_NTC_RANGE,	S_FAULT_NTC_RANGE_ACTION },
	{ LINK_FAULT_OVERTEMP,		S_FAULT_OVERTEMP,	S_FAULT_OVERTEMP_ACTION },
	{ LINK_FAULT_HEAT_NO_EFFECT,	S_FAULT_HEAT,		S_FAULT_HEAT_ACTION },
	{ LINK_FAULT_PHASE_TIME,	S_FAULT_PHASE_TIME,	S_FAULT_RESTART_ACTION },
	{ LINK_FAULT_CYCLE_TIME,	S_FAULT_CYCLE_TIME,	S_FAULT_RESTART_ACTION },
	{ LINK_FAULT_OUTPUTS,		S_FAULT_OUTPUTS,	S_FAULT_OUTPUTS_ACTION },
	{ LINK_FAULT_VALVE_TIME,	S_FAULT_VALVE_TIME,	S_FAULT_VALVE_TIME_ACTION },
	{ LINK_FAULT_AUX_INPUT,		S_FAULT_AUX_INPUT,	S_FAULT_AUX_INPUT_ACTION },
	{ LINK_FAULT_DOOR_RELEASE,	S_FAULT_DOOR_RELEASE,	S_FAULT_DOOR_RELEASE_ACTION },
	{ LINK_FAULT_WATCHDOG,		S_FAULT_WATCHDOG,	S_FAULT_WATCHDOG_ACTION },
	{ LINK_FAULT_INTERRUPTED,	S_FAULT_INTERRUPTED,	S_FAULT_INTERRUPTED_ACTION },
};


static const struct fault_text *lookup(uint8_t code)
{
	for (size_t i = 0; i < sizeof(faults) / sizeof(faults[0]); i++)
		if (faults[i].code == code)
			return &faults[i];
	return NULL;
}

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
	const struct fault_text *f = lookup(code);

	lay_colour(COL_FAULT);
	lay_text(LINE_MAIN, str(S_FAULT_CODE), code);
	lay_str(LINE_SUB, f ? f->text : S_FAULT_UNKNOWN);
	if (f)
		lay_str(LINE_DETAIL, f->action);
	lay_str(LINE_HINT, code == LINK_FAULT_INTERRUPTED ? S_HINT_DRAIN : S_HINT_ACK);
}

const struct screen scr_fault = {
	.key = key,
	.render = render,
	.active = active,
	.track = track,
	.door_release = true,
};
