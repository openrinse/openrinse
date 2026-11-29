// Update check requested by a network service (MQTT button); implemented by the updater
#pragma once

#include <stdbool.h>

// Starts an update check and returns at once; false if not available. Weak default in mqtt.c returns false
bool update_check_request(void);
