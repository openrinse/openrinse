#include <stdio.h>
#include <time.h>

#include "esp_netif_ip_addr.h"
#include "esp_timer.h"

#include "auth.h"
#include "build_id.h"
#include "update.h"
#include "cycles.h"
#include "settings.h"
#include "pumps.h"
#include "status.h"
#include "uistrings.h"
#include "wallclock.h"

#define NAME(tab, i)	((unsigned)(i) < sizeof(tab) / sizeof(tab[0]) && tab[i] ? tab[i] : "?")

static const char *const state_names[] = { "idle", "prefill", "running", "paused", "cancelling" };
static const char *const pause_names[] = { "none", "user", "door", "water", "rinse_manual" };
static const char *const phase_names[] = {
	[LINK_PH_EMPTY] = "empty", [LINK_PH_DRAIN] = "drain", [LINK_PH_FILL] = "fill", [LINK_PH_BATH] = "bath",
	[LINK_PH_BATH_PULSED] = "bath_pulsed", [LINK_PH_DRY] = "dry", [LINK_PH_WAIT] = "wait",
	[LINK_PH_DOOR_DRY] = "door_dry", [LINK_PH_UV] = "uv",
};

// <name>: local "HH:MM", <name>_unix
static void add_time(cJSON *j, const char *name, time_t t)
{
	struct tm tm;
	char buf[8], unix_name[16];

	if (!wallclock_local(t, &tm))
		return;
	snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
	snprintf(unix_name, sizeof(unix_name), "%s_unix", name);
	cJSON_AddStringToObject(j, name, buf);
	cJSON_AddNumberToObject(j, unix_name, (double)t);
}

// Start held by do not disturb: planned start and finish while the time is known
static void add_wait(cJSON *j, const struct cmd_wait *w)
{
	const struct cycle_def *def = cycle_get(w->sel.id);

	cJSON_AddStringToObject(j, "cycle", def->key);
	cJSON_AddStringToObject(j, "recipe", def->name);
	if (!w->start)
		return;
	add_time(j, "start", w->start);
	add_time(j, "finish", (w->start + cycle_duration_s(&w->sel) + 30) / 60 * 60);
}

static void add_cycle(cJSON *j, const struct link_status *st)
{
	cJSON_AddStringToObject(j, "cycle", cycle_recipe_key(st->recipe));
	cJSON_AddStringToObject(j, "recipe", cycle_recipe_name(st->recipe));
	cJSON_AddNumberToObject(j, "phase", st->phase);
	cJSON_AddStringToObject(j, "phase_type", NAME(phase_names, st->phase_type & LINK_PH_TYPE_MASK));
	cJSON_AddNumberToObject(j, "phase_elapsed", st->phase_elapsed_s);
	cJSON_AddNumberToObject(j, "phase_total", st->phase_total_s);
	cJSON_AddNumberToObject(j, "remaining", st->remaining_s);
	if (st->state == LINK_ST_PAUSED)
		cJSON_AddStringToObject(j, "pause", NAME(pause_names, st->pause_reason));
	add_time(j, "finish", wallclock_finish(st->remaining_s));
}

static void add_machine(cJSON *j, const struct app_state *a)
{
	const struct linkm_snapshot *s = &a->link;
	const struct link_status *st = &s->st;
	bool waiting = a->wait.active && st->state == LINK_ST_IDLE;
	uint8_t fault;

	cJSON_AddBoolToObject(j, "link", s->up);
	if (!s->status_valid) {
		cJSON_AddStringToObject(j, "state", "unknown");
		return;
	}
	cJSON_AddStringToObject(j, "state", waiting ? "waiting" : NAME(state_names, st->state));
	if (waiting)
		add_wait(j, &a->wait);
	else if (st->state != LINK_ST_IDLE)
		add_cycle(j, st);
	if (st->temp_dc == LINK_TEMP_INVALID)
		cJSON_AddNullToObject(j, "temp");
	else
		cJSON_AddNumberToObject(j, "temp", st->temp_dc / 10.0);
	cJSON_AddNumberToObject(j, "setpoint", st->setpoint_c);
	cJSON_AddBoolToObject(j, "door_open", st->inputs & LINK_IN_DOOR_OPEN);
	cJSON_AddBoolToObject(j, "tank_full", st->inputs & LINK_IN_TANK_FULL);
	fault = st->fault ? st->fault : s->power_lost ? LINK_FAULT_INTERRUPTED : 0;
	cJSON_AddNumberToObject(j, "fault", fault);
	if (fault)
		cJSON_AddStringToObject(j, "fault_text", str(str_fault(fault)));
}

cJSON *status_cart_json(const struct cart_info *ci)
{
	cJSON *c = cJSON_CreateObject();

	cJSON_AddBoolToObject(c, "present", ci->present);
	if (!ci->present)
		return c;
	cJSON_AddStringToObject(c, "type", ci->name);
	cJSON_AddNumberToObject(c, "count", ci->count);
	if (ci->full)
		cJSON_AddNumberToObject(c, "full", ci->full);
	else
		cJSON_AddNullToObject(c, "full");
	return c;
}

cJSON *status_reservoir_json(const struct app_state *a)
{
	cJSON *r;

	if (!a->reservoir)
		return cJSON_CreateNull();
	r = cJSON_CreateObject();
	cJSON_AddNumberToObject(r, "count", a->reservoir_left);
	cJSON_AddNumberToObject(r, "full", a->reservoir_full);
	return r;
}

void status_build(char *buf, size_t len)
{
	snprintf(buf, len, "0x%08lx%s", (unsigned long)OPENRINSE_BUILD_ID, OPENRINSE_BUILD_DIRTY ? "-dirty" : "");
}

static void add_system(cJSON *j, const struct app_state *a)
{
	esp_ip4_addr_t ip = { .addr = a->ip };
	char buf[24];
	struct tm tm;

	cJSON_AddBoolToObject(j, "remote_start", settings_get(SET_REMOTE_START));
	cJSON_AddBoolToObject(j, "password_set", auth_is_set());
	cJSON_AddBoolToObject(j, "wifi", a->wifi_up);
	snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip));
	cJSON_AddStringToObject(j, "ip", a->ip ? buf : "");
	if (wallclock_local(time(NULL), &tm)) {
		strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
		cJSON_AddStringToObject(j, "time", buf);
	}
	cJSON_AddNumberToObject(j, "api", STATUS_API_VERSION);
	cJSON_AddStringToObject(j, "version", update_version());
	status_build(buf, sizeof(buf));
	cJSON_AddStringToObject(j, "build", buf);
	cJSON_AddNumberToObject(j, "uptime", (double)(esp_timer_get_time() / 1000000));
}

const char *const status_pump_names[PUMPS] = { "detergent", "rinse_aid" };

// Pumps without coast-down after their last dose
static void add_pumps(cJSON *j, uint8_t warnings)
{
	cJSON *w = cJSON_AddArrayToObject(j, "pump_warning");

	for (int i = 0; i < PUMPS; i++)
		if (warnings & 1u << i)
			cJSON_AddItemToArray(w, cJSON_CreateString(status_pump_names[i]));
}

void status_json(cJSON *j, const struct app_state *a)
{
	add_machine(j, a);
	cJSON_AddItemToObject(j, "cassette", a->cart_valid ? status_cart_json(&a->cart) : cJSON_CreateNull());
	cJSON_AddItemToObject(j, "reservoir", status_reservoir_json(a));
	add_pumps(j, a->pump_warnings);
	add_system(j, a);
}
