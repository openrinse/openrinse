// Buzzer tones and melodies: LEDC high-speed timer 0, channel 0
#pragma once

#include <stdbool.h>

// Melody settings SET_*_MELODY; built-in melody if empty. In priority order: only an equal or higher one interrupts
enum melody {
	MELODY_START,
	MELODY_FINISH,
	MELODY_ATTENTION,		// action needed, no fault
	MELODY_FAULT,
	MELODY_COUNT
};

void sound_init(void);
void sound_beep(int hz, int ms);
void sound_key_click(void);
// A tone or a melody of equal or higher priority started later stops a playing melody
void sound_melody(enum melody m);
// Plays a built-in melody by name (start, finish, fault, attention) or RTTTL text; false if neither
bool sound_preview(const char *text);
