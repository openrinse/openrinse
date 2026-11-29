// Web, API and control port password: PBKDF2-HMAC-SHA256 hash in NVS (docs/firmware-design.md 6.9)
#pragma once

#include <stdbool.h>

#define AUTH_PASS_MIN		8
#define AUTH_PASS_MAX		63

void auth_init(void);
bool auth_is_set(void);
// Stores a new password; false if the length is out of range or the NVS write failed
bool auth_set(const char *pass);
void auth_clear(void);
// Constant time compare of the derived hash; false if no password is set
bool auth_check(const char *pass);
