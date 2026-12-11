// Do-not-disturb ranges: "HH:MM-HH:MM[,...]" in local time, start inclusive, end exclusive, end before start crosses midnight.
#pragma once

#include <stdbool.h>

#define DND_RANGES	4
#define DND_TEXT_MAX	(DND_RANGES * 12 - 1)

// Empty is valid (off). Ranges covering the whole day are not: a held start would never run
bool dnd_valid(const char *s);
// Minutes from minute of day now until outside all ranges; 0: outside, or s not valid
unsigned dnd_left(const char *s, unsigned now);
