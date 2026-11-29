#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cycles.h"
#include "mqtt_ha.h"

// Templates render "None" for missing values: Home Assistant shows those as unknown. Booleans render as
// "True"/"False".
#define STATE(tpl)	"\"stat_t\":\"~/state\",\"val_tpl\":\"" tpl "\""
#define CMD(name)	"\"cmd_t\":\"~/cmd/" name "\""
#define BOOL		",\"pl_on\":\"True\",\"pl_off\":\"False\""
#define CLASS(c)	",\"dev_cla\":\"" c "\""
#define ICON(i)		",\"ic\":\"mdi:" i "\""
#define DIAG		",\"ent_cat\":\"diagnostic\""
#define CART		"value_json.cassette and value_json.cassette.present"

struct entity {
	const char *comp;
	const char *obj;
	const char *name;
	const char *extra;
};

static const struct entity entities[] = {
	{ "sensor", "state", "State", STATE("{{value_json.state}}") ICON("dishwasher") },
	{ "sensor", "cycle", "Cycle", STATE("{{value_json.recipe|default('none')}}") },
	{ "sensor", "phase", "Phase", STATE("{{value_json.phase_type|default('none')}}") },
	{ "sensor", "remaining", "Remaining",
	  STATE("{{((value_json.remaining|default(0))/60)|round(0,'ceil')|int}}") CLASS("duration")
	  ",\"unit_of_meas\":\"min\"" },
	{ "sensor", "finish", "Finish",
	  STATE("{{value_json.finish_unix|int|timestamp_custom('%Y-%m-%dT%H:%M:%S+00:00',false)"
		" if value_json.finish_unix is defined else None}}") CLASS("timestamp") },
	{ "sensor", "temperature", "Temperature",
	  STATE("{{value_json.temp|default(None)}}") CLASS("temperature")
	  ",\"unit_of_meas\":\"°C\",\"stat_cla\":\"measurement\"" },
	{ "sensor", "cassette", "Cassette", STATE("{{value_json.cassette.type if " CART " else 'none'}}") },
	{ "sensor", "cassette_count", "Cassette count",
	  STATE("{{value_json.cassette.count if " CART " else None}}") ICON("counter") },
	{ "sensor", "fault_code", "Fault code", STATE("{{value_json.fault|default(None)}}") DIAG },
	{ "binary_sensor", "door", "Door", STATE("{{value_json.door_open|default(None)}}") BOOL CLASS("door") },
	{ "binary_sensor", "tank", "Tank water", STATE("{{value_json.tank_full|default(None)}}") BOOL CLASS("moisture") },
	{ "binary_sensor", "fault", "Fault", STATE("{{(value_json.fault|default(0))>0}}") BOOL CLASS("problem") },
	{ "binary_sensor", "link", "Link", STATE("{{value_json.link}}") BOOL CLASS("connectivity") DIAG },
	{ "binary_sensor", "remote_start", "Remote start", STATE("{{value_json.remote_start}}") BOOL DIAG },
	{ "select", "cycle_select", "Cycle selection", CMD("cycle") ",\"stat_t\":\"~/cycle\"" },
	{ "button", "start", "Start", CMD("start") ICON("play") },
	{ "button", "pause", "Pause", CMD("pause") ICON("pause") },
	{ "button", "resume", "Resume", CMD("resume") ICON("play-pause") },
	{ "button", "cancel", "Cancel", CMD("cancel") ICON("stop") },
	{ "button", "update_check", "Check for update", CMD("update_check") ",\"ent_cat\":\"config\"" },
};

#define ENTITY_COUNT	(sizeof(entities) / sizeof(entities[0]))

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
	return i < ENTITY_COUNT && !strcmp(entities[i].comp, "select");
}

bool mqtt_ha_topic(unsigned i, const struct mqtt_dev *d, char *topic, size_t len)
{
	int n;

	if (i >= ENTITY_COUNT)
		return false;
	n = snprintf(topic, len, "%s/%s/" MQTT_ROOT "_%s/%s/config", d->prefix, entities[i].comp, d->id,
		     entities[i].obj);
	return n > 0 && (size_t)n < len;
}

static void put_cycles(struct out *o, uint32_t hidden)
{
	bool first = true;

	put(o, ",\"ops\":[");
	for (unsigned c = 0; c < CYC_COUNT; c++) {
		if (hidden >> c & 1)
			continue;
		put(o, "%s\"%s\"", first ? "" : ",", cycle_get(c)->name);
		first = false;
	}
	put(o, "]");
}

int mqtt_ha_config(unsigned i, const struct mqtt_dev *d, char *buf, size_t len)
{
	struct out o = { buf, len, 0, false };
	const struct entity *e;

	if (i >= ENTITY_COUNT || !len)
		return -1;
	e = &entities[i];
	put(&o, "{\"~\":\"" MQTT_ROOT "/%s\",\"name\":\"%s\",\"uniq_id\":\"" MQTT_ROOT "_%s_%s\","
		"\"avty_t\":\"~/availability\",%s", d->id, e->name, d->id, e->obj, e->extra);
	if (mqtt_ha_uses_cycles(i))
		put_cycles(&o, d->hidden_cycles);
	put(&o, ",\"dev\":{\"ids\":[\"%s\"],\"name\":\"%s\",\"mf\":\"openrinse\",\"mdl\":\"Smart dishwasher\","
		"\"sw\":\"%s\",\"cu\":\"http://%s.local/\"}}", d->host, d->host, d->sw, d->host);
	return o.overflow ? -1 : (int)o.n;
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
