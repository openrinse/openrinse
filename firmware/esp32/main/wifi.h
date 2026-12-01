// Wi-Fi station, setup access point (portal mode), host name and mDNS: docs/firmware-design.md 6.9
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_SSID_MAX		32
#define WIFI_PASS_MIN		8
#define WIFI_PASS_MAX		63
#define WIFI_HOST_MAX		16	// "openrinse-" and 6 hex digits
#define WIFI_AP_IP		"192.168.4.1"
#define WIFI_SETUP_URL		"http://" WIFI_AP_IP "/setup"

enum wifi_state {
	WIFI_NO_SSID,
	WIFI_CONNECTING,
	WIFI_CONNECTED,
};

// Stored in the event log: append only
enum wifi_portal_reason {
	WIFI_PORTAL_STOPPED,
	WIFI_PORTAL_NO_SSID,
	WIFI_PORTAL_REQUEST,
	WIFI_PORTAL_FAILURES,
};

// Stored in the event log: append only
enum wifi_cred_src {
	WIFI_CRED_AP,
	WIFI_CRED_STATION,
};

struct wifi_info {
	enum wifi_state state;
	bool portal;
	uint8_t ap_clients;
	int8_t rssi;			// 0 without connection
	uint16_t failures;		// consecutive failed station connections
	char ssid[WIFI_SSID_MAX + 1];
};

struct wifi_scan_ap {
	char ssid[WIFI_SSID_MAX + 1];
	int8_t rssi;
	bool open;
};

void wifi_start(void);
bool wifi_up(void);
// IPv4 address of the station, "-" without connection
void wifi_ip(char *buf, size_t len);
// Network byte order, 0 without connection
uint32_t wifi_ip_addr(void);
enum wifi_state wifi_state(void);
// "openrinse-<id>", id: last 3 bytes of the station MAC
const char *wifi_hostname(void);
bool wifi_portal_active(void);
// Starts the setup access point; returns at once, any task
void wifi_portal_request(void);
void wifi_info(struct wifi_info *wi);
// Empty or WIFI_PASS_MIN..WIFI_PASS_MAX characters
bool wifi_pass_valid(const char *pass);
// Stores the credentials and reconnects the station; false if invalid or not stored
bool wifi_credentials_set(const char *ssid, const char *pass, enum wifi_cred_src src);
// Blocking scan, strongest first, one entry per SSID; -1 on failure. Briefly disturbs the access point
int wifi_scan(struct wifi_scan_ap *aps, int max);
// Network byte order; 0 if the access point is down
uint32_t wifi_ap_ip_addr(void);
