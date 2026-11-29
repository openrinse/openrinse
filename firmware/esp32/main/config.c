// Compatibility layer for ui.c on settings and commands; removed when the UI moves to the new interfaces
#include <string.h>

#include "commands.h"
#include "config.h"
#include "settings.h"

_Static_assert(CONFIG_SRC_DEVICE == (int)SETTING_SRC_DEVICE && CONFIG_SRC_NETWORK == (int)SETTING_SRC_NETWORK,
	       "config_src");
_Static_assert(CONFIG_FILL == (int)SET_FILL && CONFIG_REMOTE_START == (int)SET_REMOTE_START &&
	       CONFIG_DOSE_WITHOUT_CASSETTE == (int)SET_DOSE_WITHOUT_CASSETTE &&
	       CONFIG_STANDBY_S == (int)SET_STANDBY_S && CONFIG_HIDDEN_CYCLES == (int)SET_HIDDEN_CYCLES,
	       "config_key");

unsigned config_get(enum config_key key)
{
	return settings_get((enum setting_id)key);
}

esp_err_t config_set(enum config_key key, unsigned value, enum config_src src)
{
	return settings_set((enum setting_id)key, value, (enum setting_src)src) ? ESP_ERR_INVALID_ARG : ESP_OK;
}

static bool two_values(const struct setting_def *d)
{
	return d && (d->type == SETTING_BOOL || d->type == SETTING_ENUM);
}

unsigned config_max(enum config_key key)
{
	const struct setting_def *d = settings_def((enum setting_id)key);

	return d ? d->max : 0;
}

const char *config_name(enum config_key key)
{
	const struct setting_def *d = settings_def((enum setting_id)key);

	return d ? d->name : "?";
}

const char *config_value_name(enum config_key key, unsigned value)
{
	const struct setting_def *d = settings_def((enum setting_id)key);

	if (!two_values(d))
		return NULL;
	if (d->type == SETTING_BOOL)
		return value & 1 ? "on" : "off";
	return value < SETTING_ENUM_MAX && d->names[value] ? d->names[value] : "?";
}

bool config_cycle_visible(uint8_t id)
{
	return settings_cycle_visible(id);
}

void config_recent(struct cycle_sel *sel)
{
	settings_recent_cycle(sel);
}

void config_set_recent(const struct cycle_sel *sel)
{
	settings_set_recent_cycle(sel);
}

bool cart_request(enum cart_op op, const struct cycle_sel *sel, uint8_t fill)
{
	static const uint8_t types[] = {
		[CART_OP_READ]		= CMD_CART_READ,
		[CART_OP_REFILL]	= CMD_CART_REFILL,
		[CART_OP_START]		= CMD_START,
	};
	struct cmd_req rq = { 0 };

	if ((unsigned)op >= sizeof(types) || (op == CART_OP_START && !sel) || cmd_busy())
		return false;
	rq.type = types[op];
	if (op == CART_OP_START) {
		rq.start.sel = *sel;
		rq.start.fill = fill;
	}
	return cmd_submit(&rq, CMD_SRC_DEVICE, NULL) == CMD_OK;
}

// A START refused by the STM32 is reported as CART_OK with start.link_res set, as before
static uint8_t cart_result(const struct cmd_done *d)
{
	switch (d->res) {
	case CMD_OK:
		return CART_OK;
	case CMD_ERR_CART:
		return d->cart_res;
	case CMD_ERR_LINK:
		return d->type == CMD_START ? CART_OK : CART_ERR_LINK;
	case CMD_ERR_INCOMPATIBLE:
		return CART_ERR_LINK;
	default:
		return CART_ERR_BUSY;
	}
}

void cart_get(struct cart_snapshot *s)
{
	struct cmd_done d;

	memset(s, 0, sizeof(*s));
	s->valid = cart_last(&s->ci);
	s->busy = cmd_busy();
	cmd_last_src(CMD_SRC_DEVICE, &d);
	s->done = d.ticket;
	s->op = d.type == CMD_START ? CART_OP_START : d.type == CMD_CART_REFILL ? CART_OP_REFILL : CART_OP_READ;
	s->res = cart_result(&d);
	s->start = d.start;
}
