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
	CHECK(mqtt_ha_count() >= 19);
	for (unsigned i = 0; i < mqtt_ha_count(); i++) {
		CHECK(mqtt_ha_topic(i, &d, t, sizeof(t)));
		CHECK(!strncmp(t, prefix, MQTT_PREFIX_MAX));
		n = mqtt_ha_config(i, &d, b, sizeof(b));
		CHECK(n > 0 && n < MQTT_PAYLOAD_MAX - 64);
		CHECK_EQ(strlen(b), n);
		CHECK(depth_ok(b));
		CHECK(strstr(b, "\"uniq_id\":\"openrinse_a1b2c3_"));
		CHECK(strstr(b, "\"ids\":[\"openrinse-a1b2c3\"]"));
		CHECK(strstr(b, "\"avty_t\":\"~/availability\""));
		CHECK_EQ(mqtt_ha_config(i, &d, b, n), -1);
	}
	CHECK(!mqtt_ha_topic(mqtt_ha_count(), &d, t, sizeof(t)));
	CHECK_EQ(mqtt_ha_config(mqtt_ha_count(), &d, b, sizeof(b)), -1);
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
