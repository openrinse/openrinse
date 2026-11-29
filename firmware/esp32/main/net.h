// Wi-Fi station, HTTP OTA (POST /ota), TCP control port
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void net_start(void);
bool net_wifi_up(void);
// IPv4 address of the station, "-" without connection
void net_ip(char *buf, size_t len);
// Network byte order, 0 without connection
uint32_t net_ip_addr(void);
