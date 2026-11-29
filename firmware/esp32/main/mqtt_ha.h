// Home Assistant MQTT topics and discovery payloads, broker URI and prefix checks. No ESP-IDF dependencies (host
// tested). Topic layout: docs/firmware-design.md 6.10.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MQTT_ROOT		"openrinse"
#define MQTT_PREFIX_MAX		32
#define MQTT_TOPIC_MAX		96
#define MQTT_PAYLOAD_MAX	1024	// esp-mqtt buffer size, in and out

struct mqtt_dev {
	const char *id;			// device id, 6 hex digits
	const char *host;		// "openrinse-<id>"
	const char *prefix;		// discovery prefix
	const char *sw;			// build string
	uint32_t hidden_cycles;		// SET_HIDDEN_CYCLES: left out of the cycle select
};

unsigned mqtt_ha_count(void);
// Discovery topic of entity i; false if it does not fit
bool mqtt_ha_topic(unsigned i, const struct mqtt_dev *d, char *topic, size_t len);
// Discovery payload of entity i; payload length, -1 if it does not fit
int mqtt_ha_config(unsigned i, const struct mqtt_dev *d, char *buf, size_t len);
// Entity i uses the cycle select options (rebuilt when hidden cycles change)
bool mqtt_ha_uses_cycles(unsigned i);

// Cycle by select option (cycle name) or key; -1 if unknown
int mqtt_ha_cycle_find(const char *s);

// mqtt://host[:port] or mqtts://host[:port], empty allowed (off)
bool mqtt_uri_valid(const char *s);
// 1..MQTT_PREFIX_MAX of [A-Za-z0-9_-] and inner '/'
bool mqtt_prefix_valid(const char *s);
