// Backlight, key LEDs and interior LED requests
#pragma once

#include <stdbool.h>

#include "app.h"

#define LIGHTS_STEP_MS		10	// lights_step() period
#define LIGHTS_FADE_OUT_MS	3000
#define LIGHTS_FADE_IN_MS	500

void lights_init(void);
// Backlight and key LEDs fade-in
void lights_on(void);
// Standby: backlight, key LEDs and interior LED fade out or back in
void lights_fade_out(void);
void lights_fade_in(void);
// End of the fade-out
void lights_dark(void);
// Input task
void lights_step(void);
// LVGL task, every tick: interior LED from the settings and standby, sent (CMD_LED) when it changes; allowed: link
// up, no device command pending
void lights_interior_update(const struct app_state *s, bool allowed);
