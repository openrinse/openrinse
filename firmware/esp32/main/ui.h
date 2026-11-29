// Display, buttons, touch key and tone
#pragma once

#include <stdbool.h>
#include <stddef.h>

void ui_start(void);
bool ui_running(void);
void ui_beep(int hz, int ms);
void ui_status(char *buf, size_t len);
// Control port requests, applied by the next UI tick; false: UI not running or standby not allowed on this screen
bool ui_standby(void);
bool ui_wake(void);
// Viewport test pattern on top of all screens; a key press or ui_pattern(false) removes it
bool ui_pattern(bool on);
const char *ui_standby_state(void);
