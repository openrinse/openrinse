// Wi-Fi station
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void wifi_start(void);
bool wifi_up(void);
// IPv4 address of the station, "-" without connection
void wifi_ip(char *buf, size_t len);
// Network byte order, 0 without connection
uint32_t wifi_ip_addr(void);
