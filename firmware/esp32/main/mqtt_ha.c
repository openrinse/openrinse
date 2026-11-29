#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cycles.h"
#include "link_msg.h"
#include "mqtt_ha.h"

// Templates render "None" for missing values: Home Assistant shows those as unknown. Booleans render as
// "True"/"False".
#define STATE(tpl)	"\"stat_t\":\"~/state\",\"val_tpl\":\"" tpl "\""
#define ATTR(tpl)	",\"json_attr_t\":\"~/state\",\"json_attr_tpl\":\"{{ {" tpl "}|tojson }}\""
#define CMD(name)	"\"cmd_t\":\"~/cmd/" name "\""
#define BOOL		",\"pl_on\":\"True\",\"pl_off\":\"False\""
#define CLASS(c)	",\"dev_cla\":\"" c "\""
#define ICON(i)		",\"ic\":\"mdi:" i "\""
#define DIAG		",\"ent_cat\":\"diagnostic\""
#define CART		"value_json.cassette and value_json.cassette.present"

enum activity {
	ACT_IDLE,
	ACT_RUNNING,
	ACT_PAUSED,
	ACT_DOOR_OPEN,
	ACT_TANK_NOT_FULL,
	ACT_CANCELLING,
	ACT_FAULT,
	ACT_NO_LINK,
	ACT_COUNT
};

static const char *const activities[ACT_COUNT] = {
	[ACT_IDLE] = "idle", [ACT_RUNNING] = "running", [ACT_PAUSED] = "paused", [ACT_DOOR_OPEN] = "door_open",
	[ACT_TANK_NOT_FULL] = "tank_not_full", [ACT_CANCELLING] = "cancelling", [ACT_FAULT] = "fault",
	[ACT_NO_LINK] = "no_link",
};

enum options {
	OPT_NONE,
	OPT_ACTIVITY,
	OPT_CYCLES,
};

struct entity {
	const char *comp;
	const char *obj;
	const char *name;
	const char *avail;		// second availability topic, NULL: device availability only
	enum options ops;
	const char *extra;
};

static const struct entity entities[] = {
	{ "sensor", "state", "State", NULL, OPT_ACTIVITY,
	  STATE("{{value_json.activity}}") CLASS("enum") ICON("dishwasher")
	  ATTR("'cycle':value_json.recipe|default(None),'phase':value_json.phase_type|default(None)") },
	{ "sensor", "remaining", "Remaining time", NULL, OPT_NONE,
	  STATE("{{((value_json.remaining|default(0))/60)|round(0,'ceil')|int}}") CLASS("duration")
	  ",\"unit_of_meas\":\"min\"" },
	{ "sensor", "finish", "Finish time", NULL, OPT_NONE,
	  STATE("{{value_json.finish_unix|int|timestamp_custom('%Y-%m-%dT%H:%M:%S+00:00',false)"
		" if value_json.finish_unix is defined else None}}") CLASS("timestamp") },
	{ "sensor", "temperature", "Water temperature", NULL, OPT_NONE,
	  STATE("{{value_json.temp|default(None)}}") CLASS("temperature")
	  ",\"unit_of_meas\":\"°C\",\"stat_cla\":\"measurement\"" DIAG },
	{ "sensor", "cassette", "Cassette type", NULL, OPT_NONE,
	  STATE("{{value_json.cassette.type if " CART " else 'none'}}") DIAG },
	{ "sensor", "cassette_remaining", "Cassette remaining", NULL, OPT_NONE,
	  STATE("{{value_json.cassette.count if " CART " else None}}") ICON("counter") },
	{ "binary_sensor", "door", "Door", NULL, OPT_NONE,
	  STATE("{{value_json.door_open|default(None)}}") BOOL CLASS("door") },
	{ "sensor", "water_tank", "Water tank", NULL, OPT_NONE,
	  STATE("{{('Full' if value_json.tank_full else 'Not full') if value_json.tank_full is defined else None}}")
	  ICON("water") },
	{ "sensor", "fault_text", "Fault", NULL, OPT_NONE,
	  STATE("{{value_json.fault_text|default('No fault')}}") ICON("alert-circle-outline")
	  ATTR("'code':value_json.fault|default(None)") },
	{ "select", "cycle_select", "Cycle", MQTT_START_AVAIL, OPT_CYCLES, CMD("cycle") ",\"stat_t\":\"~/cycle\"" },
	{ "button", "start", "Start", MQTT_START_AVAIL, OPT_NONE, CMD("start") ICON("play") },
	{ "button", "cancel", "Cancel", MQTT_CANCEL_AVAIL, OPT_NONE, CMD("cancel") ICON("stop") },
};

#define ENTITY_COUNT	(sizeof(entities) / sizeof(entities[0]))

// Entities of earlier versions: their retained discovery configs are cleared
static const struct {
	const char *comp;
	const char *obj;
} stale[] = {
	{ "sensor", "cycle" },
	{ "sensor", "phase" },
	{ "sensor", "cassette_count" },
	{ "sensor", "fault_code" },
	{ "binary_sensor", "link" },
	{ "binary_sensor", "remote_start" },
	{ "button", "pause" },
	{ "button", "resume" },
	{ "button", "update_check" },
	{ "binary_sensor", "tank" },
	{ "binary_sensor", "fault" },
};

#define STALE_COUNT	(sizeof(stale) / sizeof(stale[0]))

struct out {
	char *buf;
	size_t len, n;
	bool overflow;
};

static void put(struct out *o, const char *fmt, ...)
{
	va_list ap;
	int r;

	if (o->overflow)
		return;
	va_start(ap, fmt);
	r = vsnprintf(o->buf + o->n, o->len - o->n, fmt, ap);
	va_end(ap);
	if (r < 0 || (size_t)r >= o->len - o->n)
		o->overflow = true;
	else
		o->n += r;
}

unsigned mqtt_ha_count(void)
{
	return ENTITY_COUNT;
}

bool mqtt_ha_uses_cycles(unsigned i)
{
	return i < ENTITY_COUNT && entities[i].ops == OPT_CYCLES;
}

static bool config_topic(const char *comp, const char *obj, const struct mqtt_dev *d, char *topic, size_t len)
{
	int n = snprintf(topic, len, "%s/%s/" MQTT_ROOT "_%s/%s/config", d->prefix, comp, d->id, obj);

	return n > 0 && (size_t)n < len;
}

bool mqtt_ha_topic(unsigned i, const struct mqtt_dev *d, char *topic, size_t len)
{
	return i < ENTITY_COUNT && config_topic(entities[i].comp, entities[i].obj, d, topic, len);
}

bool mqtt_ha_stale_topic(unsigned i, const struct mqtt_dev *d, char *topic, size_t len)
{
	return i < STALE_COUNT && config_topic(stale[i].comp, stale[i].obj, d, topic, len);
}

static void put_options(struct out *o, enum options ops, uint32_t hidden)
{
	bool first = true;

	put(o, ",\"ops\":[");
	if (ops == OPT_ACTIVITY)
		for (unsigned a = 0; a < ACT_COUNT; a++)
			put(o, "%s\"%s\"", a ? "," : "", activities[a]);
	else
		for (unsigned c = 0; c < CYC_COUNT; c++) {
			if (hidden >> c & 1)
				continue;
			put(o, "%s\"%s\"", first ? "" : ",", cycle_get(c)->name);
			first = false;
		}
	put(o, "]");
}

static void put_availability(struct out *o, const char *avail)
{
	if (avail)
		put(o, "\"avty\":[{\"t\":\"~/availability\"},{\"t\":\"~/%s\"}],\"avty_mode\":\"all\",", avail);
	else
		put(o, "\"avty_t\":\"~/availability\",");
}

int mqtt_ha_config(unsigned i, const struct mqtt_dev *d, char *buf, size_t len)
{
	struct out o = { buf, len, 0, false };
	const struct entity *e;

	if (i >= ENTITY_COUNT || !len)
		return -1;
	e = &entities[i];
	put(&o, "{\"~\":\"" MQTT_ROOT "/%s\",\"name\":\"%s\",\"uniq_id\":\"" MQTT_ROOT "_%s_%s\",",
	    d->id, e->name, d->id, e->obj);
	put_availability(&o, e->avail);
	put(&o, "%s", e->extra);
	if (e->ops != OPT_NONE)
		put_options(&o, e->ops, d->hidden_cycles);
	put(&o, ",\"dev\":{\"ids\":[\"%s\"],\"name\":\"%s\",\"mf\":\"openrinse\",\"mdl\":\"Smart dishwasher\","
		"\"sw\":\"%s\",\"cu\":\"http://%s.local/\"}}", d->host, d->host, d->sw, d->host);
	return o.overflow ? -1 : (int)o.n;
}

const char *mqtt_ha_activity(const struct mqtt_machine *m)
{
	if (!m->valid)
		return activities[ACT_NO_LINK];
	switch (m->state) {
	case LINK_ST_IDLE:
		return activities[m->fault ? ACT_FAULT : ACT_IDLE];
	case LINK_ST_PREFILL:
	case LINK_ST_RUNNING:
		return activities[ACT_RUNNING];
	case LINK_ST_PAUSED:
		return activities[m->pause == LINK_PAUSE_DOOR ? ACT_DOOR_OPEN :
				  m->pause == LINK_PAUSE_WATER ? ACT_TANK_NOT_FULL : ACT_PAUSED];
	case LINK_ST_CANCELLING:
		return activities[ACT_CANCELLING];
	default:
		return activities[ACT_NO_LINK];
	}
}

// fault: unacknowledged fault other than the interrupted notice (mqtt.c)
const char *mqtt_ha_start_block(const struct mqtt_machine *m)
{
	if (!m->valid)
		return "no link";
	if (m->busy)
		return "STM32 update";
	if (m->state != LINK_ST_IDLE)
		return "cycle running";
	if (m->fault)
		return "fault";
	if (!m->remote_start)
		return "remote start disabled";
	if (m->inputs & LINK_IN_DOOR_OPEN)
		return "door open";
	if (!m->supply && !(m->inputs & LINK_IN_TANK_FULL))
		return "tank not full";
	return NULL;
}

bool mqtt_ha_can_cancel(const struct mqtt_machine *m)
{
	return m->valid && (m->state == LINK_ST_PREFILL || m->state == LINK_ST_RUNNING || m->state == LINK_ST_PAUSED);
}

int mqtt_ha_cycle_find(const char *s)
{
	for (unsigned c = 0; c < CYC_COUNT; c++)
		if (!strcmp(s, cycle_get(c)->name))
			return c;
	return cycle_find(s);
}

static bool host_char(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
}

bool mqtt_uri_valid(const char *s)
{
	const char *p;
	char *end;
	unsigned long port;

	if (!*s)
		return true;
	if (!strncmp(s, "mqtt://", 7))
		p = s + 7;
	else if (!strncmp(s, "mqtts://", 8))
		p = s + 8;
	else
		return false;
	if (!host_char(*p))
		return false;
	while (host_char(*p))
		p++;
	if (!*p)
		return true;
	if (*p != ':' || p[1] < '0' || p[1] > '9')
		return false;
	port = strtoul(p + 1, &end, 10);
	return !*end && port >= 1 && port <= 65535;
}

static bool prefix_char(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

bool mqtt_prefix_valid(const char *s)
{
	size_t n = strlen(s);

	if (!n || n > MQTT_PREFIX_MAX || s[0] == '/' || s[n - 1] == '/')
		return false;
	for (size_t i = 0; i < n; i++)
		if (!prefix_char(s[i]) && !(s[i] == '/' && s[i + 1] != '/'))
			return false;
	return true;
}
