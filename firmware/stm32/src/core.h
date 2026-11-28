// Core logic of the power board: link protocol, cycle engine, safety supervisor, event log.
// Portable C, built for the target and for host tests.
#pragma once

#include <stdbool.h>

void core_init(void);

// Called continuously from the main loop. Returns within 1 ms.
void core_poll(void);

// True while all core modules made progress within their deadlines; the watchdog is kicked only then.
bool core_alive(void);
