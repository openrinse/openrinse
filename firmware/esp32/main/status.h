// Status JSON shared by GET /api/status and the MQTT state topic
#pragma once

#include <stddef.h>

#include "cJSON.h"

#include "app.h"

// Raised on incompatible changes of the status, settings and command JSON
#define STATUS_API_VERSION	1

void status_json(cJSON *j, const struct app_state *a);
extern const char *const status_pump_names[];
cJSON *status_cart_json(const struct cart_info *ci);
// null with SET_RESERVOIR off
cJSON *status_reservoir_json(const struct app_state *a);
// "0x<build id>[-dirty]"
#define STATUS_BUILD_MAX	20
void status_build(char *buf, size_t len);
