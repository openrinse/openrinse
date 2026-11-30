// Device confirmation of a network request: < > select confirm or reject, OK takes it
#include "confirm.h"
#include "input.h"
#include "layout.h"
#include "screen.h"

static uint32_t decided_seq, shown_seq;
static uint8_t sel;		// 0: confirm, 1: reject

static const enum str_id titles[] = {
	[CONFIRM_UPDATE] = S_CONFIRM_UPDATE,
	[CONFIRM_SETTING] = S_CONFIRM_SETTING,
	[CONFIRM_STM32_IMAGE] = S_CONFIRM_STM32_IMAGE,
};

static bool active(const struct app_state *s)
{
	return s->confirm.type != CONFIRM_NONE;
}

// The request stays shown until the confirm task has taken the decision
static void key(uint8_t key, const struct app_state *s)
{
	int o;

	if (decided_seq == s->confirm.seq)
		return;
	o = option_key(&sel, key);
	if (o < 0)
		return;
	decided_seq = s->confirm.seq;
	confirm_decide(!o);
	lay_msg("%s", str(o ? S_CONFIRM_REJECTED : S_CONFIRM_DONE));
}

static void render(const struct app_state *s)
{
	const struct confirm_info *c = &s->confirm;

	if (shown_seq != c->seq) {
		shown_seq = c->seq;
		sel = 0;
	}
	lay_role(ROLE_WARN);
	lay_icon(ICON_INFO);
	lay_str(SL_TITLE, c->type < sizeof(titles) / sizeof(titles[0]) ? titles[c->type] : S_NONE);
	lay_text(SL_BODY, "%s", c->detail);
	lay_text(SL_DETAIL, str(S_CONFIRM_TIMEOUT), (unsigned)c->remaining_s / 60, (unsigned)c->remaining_s % 60);
	if (decided_seq != c->seq)
		lay_options(sel, S_ACT_CONFIRM, S_ACT_REJECT);
}

const struct screen scr_confirm = {
	.key = key,
	.local_ok = true,
	.render = render,
	.active = active,
};
