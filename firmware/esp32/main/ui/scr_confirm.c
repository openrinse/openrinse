// Device confirmation of a network request: OK confirms, < > reject
#include "confirm.h"
#include "input.h"
#include "layout.h"
#include "screen.h"

static uint32_t decided_seq;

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
	if (key == KEY_TOUCH || decided_seq == s->confirm.seq)
		return;
	decided_seq = s->confirm.seq;
	confirm_decide(key == KEY_OK);
	lay_msg("%s", str(key == KEY_OK ? S_CONFIRM_DONE : S_CONFIRM_REJECTED));
}

static void render(const struct app_state *s)
{
	const struct confirm_info *c = &s->confirm;

	lay_colour(COL_WARN);
	lay_str(LINE_MAIN, c->type < sizeof(titles) / sizeof(titles[0]) ? titles[c->type] : S_NONE);
	lay_text(LINE_SUB, "%s", c->detail);
	lay_str(LINE_DETAIL, S_CONFIRM_FROM_NETWORK);
	lay_text(LINE_EXTRA, str(S_CONFIRM_TIMEOUT), (unsigned)c->remaining_s / 60, (unsigned)c->remaining_s % 60);
	if (decided_seq != c->seq)
		lay_str(LINE_HINT, S_HINT_REJECT_CONFIRM);
}

const struct screen scr_confirm = {
	.key = key,
	.local_ok = true,
	.render = render,
	.active = active,
};
