// Cycle end: result and duration; dismissed by any button, or after 30 s unless the start failed. None after a
// completed tank fill
#include "esp_timer.h"

#include "layout.h"
#include "screen.h"
#include "sound.h"

#define END_TIMEOUT_US		30000000

static bool saw_cycle;
static uint32_t end_seen;
static int64_t until;

static enum str_id end_text(uint16_t reason)
{
	switch (reason) {
	case LINK_END_DONE:
		return S_END_DONE;
	case LINK_END_CANCELLED:
		return S_END_CANCELLED;
	case LINK_END_ABORTED:
		return S_END_ABORTED;
	case LINK_END_START_FAILED:
		return S_END_START_FAILED;
	}
	return S_END_OTHER;
}

static void dismiss(const struct app_state *s)
{
	end_seen = s->link.cycle_ends;
	saw_cycle = false;
}

static void track(const struct app_state *s)
{
	static uint32_t ends;
	static bool tank;	// tank fill: no end screen when done

	if (s->link.cycle_ends != ends && saw_cycle) {
		if (tank && s->link.end_reason == LINK_END_DONE)
			dismiss(s);
		else if (s->link.end_reason == LINK_END_DONE)
			sound_melody(MELODY_FINISH);
		else if (s->link.end_reason == LINK_END_START_FAILED)
			sound_melody(MELODY_ATTENTION);
	}
	ends = s->link.cycle_ends;
	if (!s->link.status_valid || s->link.st.state == LINK_ST_IDLE)
		return;
	if (!saw_cycle)
		end_seen = s->link.cycle_ends;
	saw_cycle = true;
	tank = s->link.st.recipe == LINK_RCP_TANK;
}

static bool active(const struct app_state *s)
{
	return s->link.st.state == LINK_ST_IDLE && saw_cycle && s->link.cycle_ends != end_seen;
}

static void enter(void)
{
	until = esp_timer_get_time() + END_TIMEOUT_US;
}

static void key(uint8_t key, const struct app_state *s)
{
	dismiss(s);
}

static void render(const struct app_state *s)
{
	char t[24];

	lay_ok(S_ACT_CONTINUE);
	if (s->link.end_reason == LINK_END_START_FAILED) {
		lay_role(ROLE_WARN);
		lay_icon(ICON_WARN);
		lay_str(SL_TITLE, S_END_START_FAILED);
		lay_str(SL_BODY, S_END_CHECK_SUPPLY);
		return;
	}
	if (esp_timer_get_time() >= until)
		dismiss(s);
	if (s->link.end_reason == LINK_END_ABORTED) {
		lay_role(ROLE_ERROR);
		lay_icon(ICON_ERROR);
	} else {
		lay_icon(s->link.end_reason == LINK_END_DONE ? ICON_DONE : ICON_STOP);
	}
	lay_str(SL_TITLE, end_text(s->link.end_reason));
	fmt_time(t, sizeof(t), s->link.end_active_s);
	lay_text(SL_BODY, str(S_END_DURATION), t);
}

const struct screen scr_end = {
	.enter = enter,
	.key = key,
	.render = render,
	.active = active,
	.track = track,
	.door_release = true,
};
