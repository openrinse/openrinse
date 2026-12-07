// Power board screens: link down or incompatible STM32, STM32 update progress and failure
#include "input.h"
#include "layout.h"
#include "screen.h"

static bool upd_fail_acked = true;

static bool link_active(const struct app_state *s)
{
	return !s->link.up || !s->link.status_valid;
}

static bool can_update(const struct linkm_snapshot *l)
{
	return stm32_image_present() && (l->incompatible || stm32_link_dead(l));
}

static void link_key(uint8_t key, const struct app_state *s)
{
	if (key == KEY_OK && can_update(&s->link))
		ui_cmd_type(CMD_STM32_UPDATE);
}

static void link_render(const struct app_state *s)
{
	const struct linkm_snapshot *l = &s->link;

	if (l->incompatible) {
		lay_role(ROLE_WARN);
		lay_icon(ICON_DOWNLOAD);
		lay_str(SL_TITLE, S_PB_UPDATE);
		lay_text(SL_BODY, str(S_PB_PROTO), l->info.proto, LINK_PROTO);
		lay_str(SL_DETAIL, stm32_image_present() ? S_PB_IMAGE : S_PB_NO_IMAGE);
		if (stm32_image_present())
			lay_ok(S_ACT_UPDATE);
		return;
	}
	if (l->ever_up) {
		lay_role(ROLE_ERROR);
		lay_icon(ICON_ERROR);
	} else {
		lay_icon(ICON_PLUG);
	}
	lay_str(SL_TITLE, l->ever_up ? S_LINK_FAULT : S_CONNECTING);
	lay_text(SL_BODY, str(S_LINK_NO_REPLY), (unsigned long)(l->down_ms / 1000));
	if (can_update(l))
		lay_ok(S_ACT_UPDATE);
}

const struct screen scr_link = {
	.key = link_key,
	.render = link_render,
	.active = link_active,
	.standby = true,
};

static void upd_track(const struct app_state *s)
{
	static uint8_t state;

	if (s->stm32_upd.state != state && s->stm32_upd.state == UPD_FAILED)
		upd_fail_acked = false;
	state = s->stm32_upd.state;
}

static bool upd_active(const struct app_state *s)
{
	return s->stm32_upd.state == UPD_RUNNING || (s->stm32_upd.state == UPD_FAILED && !upd_fail_acked);
}

static void upd_key(uint8_t key, const struct app_state *s)
{
	if (key == KEY_OK)
		upd_fail_acked = true;
}

static void upd_render(const struct app_state *s)
{
	const struct stm32_upd_progress *u = &s->stm32_upd;

	lay_str(SL_TITLE, S_PB_UPDATE);
	if (u->state == UPD_FAILED) {
		lay_role(ROLE_ERROR);
		lay_icon(ICON_ERROR);
		lay_text(SL_BODY, str(S_UPD_FAILED), stm32_update_step_str(u->err_step),
			 stm32_update_err_str(u->err));
		lay_ok(S_ACT_OK);
	} else {
		lay_icon(ICON_DOWNLOAD);
		lay_text(SL_BODY, str(S_UPD_PROGRESS), stm32_update_step_str(u->step), u->percent);
		lay_str(SL_DETAIL, S_HINT_NO_SWITCH_OFF);
		lay_progress(u->percent * LAY_PROGRESS_MAX / 100, true);
	}
}

const struct screen scr_stm32 = {
	.key = upd_key,
	.render = upd_render,
	.active = upd_active,
	.track = upd_track,
};
