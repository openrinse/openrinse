// Debug page, frame grab and direct hardware routes; docs/firmware-design.md 6.10
#pragma once

// GET /debug, GET /api/frame, GET /api/debug, POST /api/service, POST /api/key; all with auth
void debug_register(void);
