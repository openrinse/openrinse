// ESP32 Home Assistant discovery payloads and MQTT setting checks (esp32/main/mqtt_ha.c)
#include <string.h>

#include "cycles.h"
#include "mqtt_ha.h"
#include "test.h"

static const struct mqtt_dev dev = {
	.id = "a1b2c3", .host = "openrinse-a1b2c3", .prefix = "homeassistant", .sw = "0x12345678-dirty",
};

static int depth_ok(const char *s)
{
	int depth = 0;
	bool quoted = false;

	for (; *s; s++) {
		if (*s == '"')
			quoted = !quoted;
		else if (!quoted && (*s == '{' || *s == '['))
			depth++;
		else if (!quoted && (*s == '}' || *s == ']'))
			depth--;
		if (depth < 0)
			return 0;
	}
	return depth == 0 && !quoted;
}

TEST(mqtt_discovery)
{
	struct mqtt_dev d = dev;
	char t[MQTT_TOPIC_MAX], b[MQTT_PAYLOAD_MAX];
	char prefix[MQTT_PREFIX_MAX + 1];
	int n;

	memset(prefix, 'p', MQTT_PREFIX_MAX);
	prefix[MQTT_PREFIX_MAX] = 0;
	d.prefix = prefix;
	CHECK_EQ(mqtt_ha_count(), 12);
	for (unsigned i = 0; i < mqtt_ha_count(); i++) {
		CHECK(mqtt_ha_topic(i, &d, t, sizeof(t)));
		CHECK(!strncmp(t, prefix, MQTT_PREFIX_MAX));
		n = mqtt_ha_config(i, &d, b, sizeof(b));
		CHECK(n > 0 && n < MQTT_PAYLOAD_MAX - 128);
		CHECK_EQ(strlen(b), n);
		CHECK(depth_ok(b));
		CHECK(strstr(b, "\"uniq_id\":\"openrinse_a1b2c3_"));
		CHECK(strstr(b, "\"ids\":[\"openrinse-a1b2c3\"]"));
		CHECK(strstr(b, "\"avty_t\":\"~/availability\"") ||
		      strstr(b, "\"avty\":[{\"t\":\"~/availability\"},{\"t\":\"~/"));
		CHECK_EQ(mqtt_ha_config(i, &d, b, n), -1);
	}
	CHECK(!mqtt_ha_topic(mqtt_ha_count(), &d, t, sizeof(t)));
	CHECK_EQ(mqtt_ha_config(mqtt_ha_count(), &d, b, sizeof(b)), -1);
}

static int find(const struct mqtt_dev *d, const char *comp_obj)
{
	char t[MQTT_TOPIC_MAX];

	for (unsigned i = 0; i < mqtt_ha_count(); i++)
		if (mqtt_ha_topic(i, d, t, sizeof(t)) && strstr(t, comp_obj))
			return i;
	return -1;
}

TEST(mqtt_entities)
{
	static const char *const removed[] = {
		"sensor/openrinse_a1b2c3/cycle/", "sensor/openrinse_a1b2c3/phase/", "sensor/openrinse_a1b2c3/fault_code/",
		"binary_sensor/openrinse_a1b2c3/link/", "binary_sensor/openrinse_a1b2c3/remote_start/",
		"button/openrinse_a1b2c3/pause/", "button/openrinse_a1b2c3/resume/", "button/openrinse_a1b2c3/update_check/",
		"sensor/openrinse_a1b2c3/cassette_count/", "binary_sensor/openrinse_a1b2c3/tank/",
		"binary_sensor/openrinse_a1b2c3/fault/",
	};
	char t[MQTT_TOPIC_MAX], b[MQTT_PAYLOAD_MAX];
	unsigned n;
	int i;

	for (n = 0; mqtt_ha_stale_topic(n, &dev, t, sizeof(t)); n++)
		CHECK_EQ(find(&dev, strchr(t, '/') + 1), -1);
	CHECK_EQ(n, sizeof(removed) / sizeof(removed[0]));
	for (unsigned r = 0; r < n; r++) {
		bool found = false;

		for (unsigned k = 0; k < n; k++)
			found |= mqtt_ha_stale_topic(k, &dev, t, sizeof(t)) && strstr(t, removed[r]);
		CHECK(found);
	}

	i = find(&dev, "sensor/openrinse_a1b2c3/state/");
	CHECK(i >= 0 && mqtt_ha_config(i, &dev, b, sizeof(b)) > 0);
	CHECK(strstr(b, "\"dev_cla\":\"enum\""));
	CHECK(strstr(b, "\"ops\":[\"idle\",\"running\",\"paused\",\"door_open\",\"tank_not_full\","
			"\"cancelling\",\"fault\",\"no_link\"]"));
	CHECK(strstr(b, "\"avty_t\":\"~/availability\""));

	i = find(&dev, "sensor/openrinse_a1b2c3/cassette_remaining/");
	CHECK(i >= 0 && mqtt_ha_config(i, &dev, b, sizeof(b)) > 0);
	CHECK(strstr(b, "\"name\":\"Cassette remaining\""));

	i = find(&dev, "button/openrinse_a1b2c3/start/");
	CHECK(i >= 0 && mqtt_ha_config(i, &dev, b, sizeof(b)) > 0);
	CHECK(strstr(b, "{\"t\":\"~/" MQTT_START_AVAIL "\"}],\"avty_mode\":\"all\""));
	i = find(&dev, "select/openrinse_a1b2c3/cycle_select/");
	CHECK(i >= 0 && mqtt_ha_config(i, &dev, b, sizeof(b)) > 0);
	CHECK(strstr(b, "{\"t\":\"~/" MQTT_START_AVAIL "\"}],\"avty_mode\":\"all\""));
	i = find(&dev, "button/openrinse_a1b2c3/cancel/");
	CHECK(i >= 0 && mqtt_ha_config(i, &dev, b, sizeof(b)) > 0);
	CHECK(strstr(b, "{\"t\":\"~/" MQTT_CANCEL_AVAIL "\"}],\"avty_mode\":\"all\""));
}

TEST(mqtt_machine_state)
{
	struct mqtt_machine m = {
		.valid = true, .state = LINK_ST_IDLE, .inputs = LINK_IN_TANK_FULL, .remote_start = true,
	};

	CHECK(!strcmp(mqtt_ha_activity(&m), "idle"));
	CHECK(!mqtt_ha_start_block(&m));
	CHECK(!mqtt_ha_can_cancel(&m));

	m.inputs = 0;
	CHECK(!strcmp(mqtt_ha_start_block(&m), "tank not full"));
	m.supply = true;
	CHECK(!mqtt_ha_start_block(&m));
	m.inputs = LINK_IN_DOOR_OPEN;
	CHECK(!strcmp(mqtt_ha_start_block(&m), "door open"));
	m.inputs = LINK_IN_TANK_FULL;
	m.remote_start = false;
	CHECK(!strcmp(mqtt_ha_start_block(&m), "remote start disabled"));
	m.remote_start = true;
	m.busy = true;
	CHECK(mqtt_ha_start_block(&m));
	m.busy = false;

	m.fault = 0x41;
	CHECK(!strcmp(mqtt_ha_activity(&m), "fault"));
	CHECK(!strcmp(mqtt_ha_start_block(&m), "fault"));
	m.fault = 0;

	m.state = LINK_ST_PREFILL;
	CHECK(!strcmp(mqtt_ha_activity(&m), "running"));
	CHECK(mqtt_ha_can_cancel(&m));
	CHECK(!strcmp(mqtt_ha_start_block(&m), "cycle running"));
	m.state = LINK_ST_RUNNING;
	CHECK(!strcmp(mqtt_ha_activity(&m), "running"));
	m.state = LINK_ST_PAUSED;
	m.pause = LINK_PAUSE_USER;
	CHECK(!strcmp(mqtt_ha_activity(&m), "paused"));
	m.pause = LINK_PAUSE_DOOR;
	CHECK(!strcmp(mqtt_ha_activity(&m), "door_open"));
	m.pause = LINK_PAUSE_WATER;
	CHECK(!strcmp(mqtt_ha_activity(&m), "tank_not_full"));
	CHECK(mqtt_ha_can_cancel(&m));
	m.state = LINK_ST_CANCELLING;
	CHECK(!strcmp(mqtt_ha_activity(&m), "cancelling"));
	CHECK(!mqtt_ha_can_cancel(&m));

	m.valid = false;
	CHECK(!strcmp(mqtt_ha_activity(&m), "no_link"));
	CHECK(!strcmp(mqtt_ha_start_block(&m), "no link"));
	CHECK(!mqtt_ha_can_cancel(&m));
}

TEST(mqtt_cycle_select)
{
	struct mqtt_dev d = dev;
	char b[MQTT_PAYLOAD_MAX];
	unsigned sel = 0, uses = 0;

	for (unsigned i = 0; i < mqtt_ha_count(); i++)
		if (mqtt_ha_uses_cycles(i)) {
			sel = i;
			uses++;
		}
	CHECK_EQ(uses, 1);
	CHECK(mqtt_ha_config(sel, &d, b, sizeof(b)) > 0);
	CHECK(strstr(b, "\"Eco 2\""));
	d.hidden_cycles = 1u << CYC_ECO2 | 1u << CYC_FLUSH;
	CHECK(mqtt_ha_config(sel, &d, b, sizeof(b)) > 0);
	CHECK(!strstr(b, "\"Eco 2\""));
	CHECK(!strstr(b, "\"Flush\""));
	CHECK(strstr(b, "\"ops\":[\"Daily\","));
	CHECK(depth_ok(b));

	CHECK_EQ(mqtt_ha_cycle_find("Eco 2"), CYC_ECO2);
	CHECK_EQ(mqtt_ha_cycle_find("eco2"), CYC_ECO2);
	CHECK_EQ(mqtt_ha_cycle_find("Custom"), CYC_CUSTOM);
	CHECK_EQ(mqtt_ha_cycle_find("PRESS"), -1);
	CHECK_EQ(mqtt_ha_cycle_find(""), -1);
}

TEST(mqtt_setting_checks)
{
	CHECK(mqtt_uri_valid(""));
	CHECK(mqtt_uri_valid("mqtt://192.168.1.10"));
	CHECK(mqtt_uri_valid("mqtt://broker.lan:1883"));
	CHECK(mqtt_uri_valid("mqtts://broker.example.org:8883"));
	CHECK(!mqtt_uri_valid("http://broker"));
	CHECK(!mqtt_uri_valid("mqtt://"));
	CHECK(!mqtt_uri_valid("mqtt://host:"));
	CHECK(!mqtt_uri_valid("mqtt://host:0"));
	CHECK(!mqtt_uri_valid("mqtt://host:65536"));
	CHECK(!mqtt_uri_valid("mqtt://host:18x3"));
	CHECK(!mqtt_uri_valid("mqtt://user:pw@host"));
	CHECK(!mqtt_uri_valid("mqtt://host/path"));
	CHECK(!mqtt_uri_valid("mqtt://ho st"));

	CHECK(mqtt_prefix_valid("homeassistant"));
	CHECK(mqtt_prefix_valid("ha/discovery"));
	CHECK(mqtt_prefix_valid("a-b_c"));
	CHECK(!mqtt_prefix_valid(""));
	CHECK(!mqtt_prefix_valid("/ha"));
	CHECK(!mqtt_prefix_valid("ha/"));
	CHECK(!mqtt_prefix_valid("ha//x"));
	CHECK(!mqtt_prefix_valid("ha/#"));
	CHECK(!mqtt_prefix_valid("ha/+"));
	CHECK(!mqtt_prefix_valid("h a"));
	CHECK(!mqtt_prefix_valid("123456789012345678901234567890123"));
}
