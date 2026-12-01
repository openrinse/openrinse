// Dosing pump without coast-down after its last dose: which pump, disconnected or seized; OK acknowledges
#include "input.h"
#include "layout.h"
#include "screen.h"
#include "sound.h"

static uint32_t acked;

static void track(const struct app_state *s)
{
	static uint32_t seen;

	if (s->pump_warning_seq != seen && s->pump_warnings)
		sound_melody(MELODY_ATTENTION);
	seen = s->pump_warning_seq;
}

static bool active(const struct app_state *s)
{
	return s->link.status_valid && s->link.st.state == LINK_ST_IDLE && s->pump_warnings &&
	       s->pump_warning_seq != acked;
}

static void key(uint8_t key, const struct app_state *s)
{
	if (key == KEY_OK)
		acked = s->pump_warning_seq;
}

static void render(const struct app_state *s)
{
	static const enum str_id title[] = { S_NONE, S_PUMP_DET, S_PUMP_RINSE, S_PUMP_BOTH };

	lay_role(ROLE_WARN);
	lay_icon(ICON_WARN);
	lay_str(SL_TITLE, title[s->pump_warnings & 3]);
	lay_str(SL_BODY, S_PUMP_NO_COAST);
	lay_str(SL_DETAIL, S_PUMP_NO_COAST_DETAIL);
	lay_ok(S_ACT_OK);
}

const struct screen scr_pump = {
	.key = key,
	.render = render,
	.active = active,
	.track = track,
	.standby = true,
	.door_release = true,
};
