// Link server: frame reception, dispatch of requests, replies, link supervision.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LINK_TIMEOUT_MS		2000u

void lsrv_init(void);
void lsrv_poll(void);
bool lsrv_link_ok(void);
uint16_t lsrv_rx_errors(void);
