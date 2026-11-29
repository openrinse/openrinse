// Captive DNS on the setup access point: every A query is answered with the access point address
#pragma once

#include <stdint.h>

// ip: address to bind to and to answer with, network byte order
void dns_start(uint32_t ip);
// Waits until the task has ended
void dns_stop(void);
