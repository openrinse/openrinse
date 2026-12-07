// ESP image update with progress. A failure is shown as a message
#include "layout.h"
#include "screen.h"

static bool writing(uint8_t state)
{
	return state == UPDATE_DOWNLOADING || state == UPDATE_INSTALLING;
}

static bool active(const struct app_state *s)
{
	return writing(s->update.state);
}

static void track(const struct app_state *s)
{
	static uint8_t state;

	if (s->update.state == UPDATE_ERROR && writing(state) && s->update.error)
		lay_msg(str(S_UPDATE_REFUSED), s->update.error);
	state = s->update.state;
}

static void key(uint8_t key, const struct app_state *s)
{
}

static void render(const struct app_state *s)
{
	const struct update_summary *u = &s->update;

	lay_icon(ICON_DOWNLOAD);
	lay_str(SL_TITLE, S_UPDATE_INSTALLING);
	if (u->state == UPDATE_INSTALLING)
		lay_str(SL_BODY, S_FIRMWARE_RESTARTING);
	else
		lay_text(SL_BODY, str(S_UPDATE_WRITING), u->progress);
	lay_progress(u->progress * LAY_PROGRESS_MAX / 100, true);
}

const struct screen scr_update = {
	.key = key,
	.render = render,
	.active = active,
	.track = track,
};
