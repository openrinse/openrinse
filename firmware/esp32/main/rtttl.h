// RTTTL melodies: "name:d=4,o=6,b=63:8c7,4e.,p,...". Defaults section in any order, each key optional
// (d=4, o=6, b=63). Notes: [duration]letter[#][.][octave][.], letters a..g, h (= b), p (rest). Whitespace ignored.
// Accepted ranges: duration 1, 2, 4, 8, 16, 32; octave 3..8; tempo 25..900 bpm. Pitch: a4 = 440 Hz.
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct rtttl {
	const char *p;
	uint8_t d, o;
	uint16_t b;
};

struct rtttl_note {
	uint16_t hz;			// 0: rest
	uint16_t ms;
};

// False if the name or defaults section is malformed
bool rtttl_begin(struct rtttl *r, const char *s);
// 1: note in *n, 0: end, -1: malformed
int rtttl_next(struct rtttl *r, struct rtttl_note *n);
// Whole melody well-formed with at least one note
bool rtttl_check(const char *s);
