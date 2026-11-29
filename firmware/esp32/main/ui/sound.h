// Piezo tones: LEDC high-speed timer 0, channel 0
#pragma once

void sound_init(void);
void sound_beep(int hz, int ms);
void sound_key_click(void);
// Three short beeps: a warning needs attention
void sound_alert(void);
