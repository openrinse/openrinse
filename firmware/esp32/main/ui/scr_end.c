// Cycle end: result and duration; dismissed by any button, or after 30 s unless the start failed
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

	if (s->link.cycle_ends != ends && s->link.end_reason == LINK_END_START_FAILED && saw_cycle)
		sound_alert();
	ends = s->link.cycle_ends;
	if (!s->link.status_valid || s->link.st.state == LINK_ST_IDLE)
		return;
	if (!saw_cycle)
		end_seen = s->link.cycle_ends;
	saw_cycle = true;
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

	if (s->link.end_reason == LINK_END_START_FAILED) {
		lay_colour(COL_WARN);
		lay_str(LINE_MAIN, S_END_START_FAILED);
		lay_str(LINE_SUB, S_END_CHECK_SUPPLY);
		lay_str(LINE_HINT, S_HINT_CONTINUE);
		return;
	}
	if (esp_timer_get_time() >= until)
		dismiss(s);
	lay_str(LINE_MAIN, end_text(s->link.end_reason));
	fmt_time(t, sizeof(t), s->link.end_active_s);
	lay_text(LINE_SUB, str(S_END_DURATION), t);
	lay_str(LINE_HINT, S_HINT_CONTINUE);
}

const struct screen scr_end = {
	.enter = enter,
	.key = key,
	.render = render,
	.active = active,
	.track = track,
	.door_release = true,
};
