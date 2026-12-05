// Display, buttons, touch key and tone
#pragma once

#include <stdbool.h>
#include <stddef.h>

void ui_start(void);
bool ui_running(void);
// During key handling: the key came from injection (/api/key), not from the device keys
bool ui_key_remote(void);
// Built-in melody name (start, finish, fault, attention) or RTTTL text; false if neither or UI not running
bool ui_sound(const char *text);
bool ui_wake(void);
const char *ui_standby_state(void);
