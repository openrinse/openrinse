// Web, API and control port password: PBKDF2-HMAC-SHA256 hash in NVS (docs/firmware-design.md 6.9)
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define AUTH_PASS_MIN		8
#define AUTH_PASS_MAX		63

void auth_init(void);
bool auth_is_set(void);
// Stores a new password; false if the length is out of range or the NVS write failed
bool auth_set(const char *pass);
void auth_clear(void);
// Constant time compare of the derived hash; false if no password is set
bool auth_check(const char *pass);
// Increments on every auth_set() and auth_clear(); for caches of verified credentials
uint32_t auth_seq(void);
// Logs a failed attempt (src: enum cmd_src, ip: peer IPv4, network byte order) and blocks for 1 s
void auth_failed(uint8_t src, uint32_t ip);
