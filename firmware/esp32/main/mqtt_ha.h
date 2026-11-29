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
#define MQTT_START_AVAIL	"start/available"
#define MQTT_CANCEL_AVAIL	"cancel/available"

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

// Discovery topic of removed entity i (cleared on connect); false if it does not fit or i is out of range
bool mqtt_ha_stale_topic(unsigned i, const struct mqtt_dev *d, char *topic, size_t len);

struct mqtt_machine {
	bool valid;			// link up, status valid
	uint8_t state;			// enum link_state
	uint8_t pause;			// enum link_pause
	uint8_t inputs;			// LINK_IN_*
	uint8_t fault;
	bool remote_start;
	bool supply;			// inlet valve fill: tank level irrelevant
	bool busy;			// STM32 update
};

// State sensor value, one of the enum options
const char *mqtt_ha_activity(const struct mqtt_machine *m);
// Reason a start is not possible, NULL if it is
const char *mqtt_ha_start_block(const struct mqtt_machine *m);
bool mqtt_ha_can_cancel(const struct mqtt_machine *m);

// Cycle by select option (cycle name) or key; -1 if unknown
int mqtt_ha_cycle_find(const char *s);

// mqtt://host[:port] or mqtts://host[:port], empty allowed (off)
bool mqtt_uri_valid(const char *s);
// 1..MQTT_PREFIX_MAX of [A-Za-z0-9_-] and inner '/'
bool mqtt_prefix_valid(const char *s);
