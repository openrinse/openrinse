// Wi-Fi station, HTTP OTA (POST /ota), TCP control port
#pragma once

#include <stdbool.h>
#include <stddef.h>

void net_start(void);
bool net_wifi_up(void);
// IPv4 address of the station, "-" without connection
void net_ip(char *buf, size_t len);
