// Home Assistant integration over MQTT with discovery: docs/firmware-design.md 6.10
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum mqtt_state {
	MQTT_OFF,			// no broker set, or paused
	MQTT_CONNECTING,
	MQTT_CONNECTED,
};

struct mqtt_info {
	enum mqtt_state state;
	bool paused;
	uint32_t sent;
	uint32_t received;
	char uri[64];
	char error[48];			// last connection error, empty if none
};

// Starts the service task; the client runs while SET_MQTT_URI is set and not paused
void mqtt_start(void);
// Disconnects and frees the client (heap for an update download) until called with false; any task
void mqtt_pause(bool pause);
void mqtt_info(struct mqtt_info *mi);
const char *mqtt_state_str(enum mqtt_state s);
