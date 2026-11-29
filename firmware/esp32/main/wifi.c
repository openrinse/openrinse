// Wi-Fi station, setup access point (portal mode), host name and mDNS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mdns.h"

#include "app.h"
#include "board.h"
#include "dns.h"
#include "evlog.h"
#include "settings.h"
#include "wallclock.h"
#include "wifi.h"

#ifdef CONFIG_OPENRINSE_DEVTOOLS
#include "secrets.h"
#endif

static const char *TAG = "wifi";

#define FAILURES_PORTAL		10
#define PORTAL_RETRY_MS		15000	// station connects scan all channels and disturb the AP
#define PORTAL_IDLE_MS		60000
#define PORTAL_CREDS_MS		(5 * 60000)
#define AP_CLIENTS_MAX		4
#define AP_CHANNEL		1	// replaced by the station channel once connected
#define TICK_MS			1000
#define SCAN_TRIES		3
#define SCAN_RETRY_MS		1500

#define NB_START		(1u << 0)
#define NB_DISCONNECTED		(1u << 1)
#define NB_GOT_IP		(1u << 2)
#define NB_CREDS		(1u << 3)
#define NB_PORTAL		(1u << 4)

static esp_netif_t *sta_netif, *ap_netif;
static TaskHandle_t task;
static char host[WIFI_HOST_MAX + 1];
static volatile uint32_t ip_addr;
static volatile bool portal, scanning;
static volatile uint8_t ap_clients;
static volatile uint16_t failures;

// Manager task only
static bool retry_pending = true, creds_connected;
static int64_t retry_at, portal_idle_since, creds_at;

// ---- state ----

bool wifi_up(void)
{
	return ip_addr != 0;
}

uint32_t wifi_ip_addr(void)
{
	return ip_addr;
}

void wifi_ip(char *buf, size_t len)
{
	esp_ip4_addr_t a = { .addr = ip_addr };

	if (a.addr)
		snprintf(buf, len, IPSTR, IP2STR(&a));
	else
		snprintf(buf, len, "-");
}

static bool ssid_stored(void)
{
	char c[2];

	settings_get_str(SET_WIFI_SSID, c, sizeof(c));
	return c[0] != 0;
}

enum wifi_state wifi_state(void)
{
	if (ip_addr)
		return WIFI_CONNECTED;
	return ssid_stored() ? WIFI_CONNECTING : WIFI_NO_SSID;
}

// Concurrent first calls write the same bytes
const char *wifi_hostname(void)
{
	uint8_t mac[6];

	if (!host[0] && esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK)
		snprintf(host, sizeof(host), "openrinse-%02x%02x%02x", mac[3], mac[4], mac[5]);
	return host;
}

bool wifi_portal_active(void)
{
	return portal;
}

uint32_t wifi_ap_ip_addr(void)
{
	esp_netif_ip_info_t ip;

	if (!portal || esp_netif_get_ip_info(ap_netif, &ip) != ESP_OK)
		return 0;
	return ip.ip.addr;
}

void wifi_info(struct wifi_info *wi)
{
	wifi_ap_record_t ap;

	memset(wi, 0, sizeof(*wi));
	wi->state = wifi_state();
	wi->portal = portal;
	wi->ap_clients = ap_clients;
	wi->failures = failures;
	settings_get_str(SET_WIFI_SSID, wi->ssid, sizeof(wi->ssid));
	if (ip_addr && esp_wifi_sta_get_ap_info(&ap) == ESP_OK)
		wi->rssi = ap.rssi;
}

static void notify(uint32_t bits)
{
	if (task)
		xTaskNotify(task, bits, eSetBits);
}

void wifi_portal_request(void)
{
	notify(NB_PORTAL);
}

bool wifi_pass_valid(const char *pass)
{
	size_t n = strlen(pass);

	return n == 0 || (n >= WIFI_PASS_MIN && n <= WIFI_PASS_MAX);
}

// Passphrase first: an SSID is never stored without its passphrase
bool wifi_credentials_set(const char *ssid, const char *pass, enum wifi_cred_src src)
{
	size_t n = strlen(ssid);

	if (!n || n > WIFI_SSID_MAX || !wifi_pass_valid(pass))
		return false;
	if (settings_set_str(SET_WIFI_PASS, pass, SETTING_SRC_INTERNAL) ||
	    settings_set_str(SET_WIFI_SSID, ssid, SETTING_SRC_INTERNAL))
		return false;
	evlog_esp(EV_WIFI_CREDENTIALS, n, src);
	notify(NB_CREDS);
	return true;
}

// ---- scan ----

static int scan_copy(struct wifi_scan_ap *aps, int max)
{
	uint16_t num = max;
	wifi_ap_record_t *rec = calloc(max, sizeof(*rec));
	int n = 0;

	if (!rec) {
		esp_wifi_clear_ap_list();
		return -1;
	}
	if (esp_wifi_scan_get_ap_records(&num, rec) != ESP_OK)
		num = 0;
	esp_wifi_clear_ap_list();
	for (int i = 0; i < num; i++) {
		const char *s = (const char *)rec[i].ssid;
		bool dup = false;

		for (int j = 0; j < n && !dup; j++)
			dup = !strcmp(aps[j].ssid, s);
		if (!s[0] || dup)
			continue;
		strlcpy(aps[n].ssid, s, sizeof(aps[n].ssid));
		aps[n].rssi = rec[i].rssi;
		aps[n].open = rec[i].authmode == WIFI_AUTH_OPEN;
		n++;
	}
	free(rec);
	return n;
}

int wifi_scan(struct wifi_scan_ap *aps, int max)
{
	esp_err_t err = ESP_FAIL;

	scanning = true;
	for (int i = 0; i < SCAN_TRIES; i++) {
		err = esp_wifi_scan_start(NULL, true);
		if (err != ESP_ERR_WIFI_STATE)
			break;
		vTaskDelay(pdMS_TO_TICKS(SCAN_RETRY_MS));
	}
	scanning = false;
	if (err != ESP_OK) {
		ESP_LOGW(TAG, "scan: %s", esp_err_to_name(err));
		return -1;
	}
	return scan_copy(aps, max);
}

// ---- events ----

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	if (base == IP_EVENT) {
		ip_event_got_ip_t *e = data;

		ip_addr = e->ip_info.ip.addr;
		app_changed();
		ESP_LOGI(TAG, "ip " IPSTR, IP2STR(&e->ip_info.ip));
		wallclock_net_up();
		notify(NB_GOT_IP);
		return;
	}
	switch (id) {
	case WIFI_EVENT_STA_START:
		notify(NB_START);
		break;
	case WIFI_EVENT_STA_DISCONNECTED:
		if (ip_addr) {
			ip_addr = 0;
			app_changed();
		}
		notify(NB_DISCONNECTED);
		break;
	case WIFI_EVENT_AP_STACONNECTED:
		ap_clients++;
		break;
	case WIFI_EVENT_AP_STADISCONNECTED:
		if (ap_clients)
			ap_clients--;
		break;
	}
}

// ---- manager task ----

static void sta_config(void)
{
	wifi_config_t c = { 0 };
	char ssid[WIFI_SSID_MAX + 1], pass[WIFI_PASS_MAX + 1];

	settings_get_str(SET_WIFI_SSID, ssid, sizeof(ssid));
	settings_get_str(SET_WIFI_PASS, pass, sizeof(pass));
	memcpy(c.sta.ssid, ssid, strlen(ssid));
	memcpy(c.sta.password, pass, strlen(pass));
	if (esp_wifi_set_config(WIFI_IF_STA, &c) != ESP_OK)
		ESP_LOGE(TAG, "station config");
}

static void creds_apply(int64_t now)
{
	esp_wifi_disconnect();
	sta_config();
	failures = 0;
	retry_pending = true;
	retry_at = now;
	if (portal) {
		creds_at = now;
		creds_connected = false;
	}
}

static void portal_start(enum wifi_portal_reason why)
{
	wifi_config_t c = {
		.ap = {
			.channel = AP_CHANNEL,
			.authmode = WIFI_AUTH_OPEN,
			.max_connection = AP_CLIENTS_MAX,
		},
	};
	esp_netif_ip_info_t ip;

	c.ap.ssid_len = strlen(host);
	memcpy(c.ap.ssid, host, c.ap.ssid_len);
	if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK || esp_wifi_set_config(WIFI_IF_AP, &c) != ESP_OK) {
		ESP_LOGE(TAG, "access point start failed");
		esp_wifi_set_mode(WIFI_MODE_STA);
		return;
	}
	ap_clients = 0;
	portal = true;
	creds_at = 0;
	portal_idle_since = esp_timer_get_time() / 1000;
	if (esp_netif_get_ip_info(ap_netif, &ip) == ESP_OK)
		dns_start(ip.ip.addr);
	evlog_esp(EV_WIFI_PORTAL, why, failures);
	ESP_LOGI(TAG, "setup access point %s", host);
	app_changed();
}

static void portal_stop(void)
{
	dns_stop();
	esp_wifi_set_mode(WIFI_MODE_STA);
	portal = false;
	ap_clients = 0;
	creds_at = 0;
	evlog_esp(EV_WIFI_PORTAL, WIFI_PORTAL_STOPPED, failures);
	failures = 0;
	app_changed();
}

static void portal_tick(int64_t now)
{
	if (!portal) {
		if (!ssid_stored())
			portal_start(WIFI_PORTAL_NO_SSID);
		else if (failures >= FAILURES_PORTAL)
			portal_start(WIFI_PORTAL_FAILURES);
		return;
	}
	if (creds_at) {
		if (creds_connected || now - creds_at >= PORTAL_CREDS_MS)
			portal_stop();
		return;
	}
	if (!ip_addr || ap_clients)
		portal_idle_since = now;
	else if (now - portal_idle_since >= PORTAL_IDLE_MS)
		portal_stop();
}

static void station_tick(int64_t now)
{
	esp_err_t err;

	if (!retry_pending || now < retry_at || scanning || !ssid_stored())
		return;
	retry_pending = false;
	err = esp_wifi_connect();
	if (err != ESP_OK) {
		ESP_LOGW(TAG, "connect: %s", esp_err_to_name(err));
		retry_pending = true;
		retry_at = now + TICK_MS;
	}
}

static void wifi_task(void *arg)
{
	for (;;) {
		uint32_t ev = 0;
		int64_t now;

		xTaskNotifyWait(0, UINT32_MAX, &ev, pdMS_TO_TICKS(TICK_MS));
		now = esp_timer_get_time() / 1000;
		if (ev & NB_START) {
			retry_pending = true;
			retry_at = now;
		}
		if (ev & NB_DISCONNECTED) {
			if (failures < UINT16_MAX)
				failures++;
			retry_pending = true;
			retry_at = now + (portal ? PORTAL_RETRY_MS : 0);
		}
		if (ev & NB_GOT_IP) {
			failures = 0;
			creds_connected = creds_at != 0;
		}
		if (ev & NB_CREDS)
			creds_apply(now);
		if (ev & NB_PORTAL && !portal)
			portal_start(WIFI_PORTAL_REQUEST);
		portal_tick(now);
		station_tick(now);
	}
}

// ---- start ----

#ifdef CONFIG_OPENRINSE_DEVTOOLS
static void dev_seed(void)
{
	if (ssid_stored() || !WIFI_SSID[0])
		return;
	if (wifi_credentials_set(WIFI_SSID, WIFI_PASS, WIFI_CRED_SEED))
		ESP_LOGW(TAG, "credentials from secrets.h stored");
	else
		ESP_LOGE(TAG, "credentials from secrets.h invalid");
}
#endif

static void mdns_start(void)
{
	if (mdns_init() != ESP_OK || mdns_hostname_set(host) != ESP_OK ||
	    mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0) != ESP_OK)
		ESP_LOGE(TAG, "mDNS start failed");
}

void wifi_start(void)
{
	static char portal_uri[] = WIFI_SETUP_URL;
	wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();

	wifi_hostname();
#ifdef CONFIG_OPENRINSE_DEVTOOLS
	dev_seed();
#endif
	ESP_ERROR_CHECK(esp_netif_init());
	ESP_ERROR_CHECK(esp_event_loop_create_default());
	sta_netif = esp_netif_create_default_wifi_sta();
	ap_netif = esp_netif_create_default_wifi_ap();
	esp_netif_set_hostname(sta_netif, host);
	if (esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, portal_uri,
				   strlen(portal_uri)) != ESP_OK)
		ESP_LOGW(TAG, "DHCP captive portal option not set");
	ESP_ERROR_CHECK(esp_wifi_init(&init));
	esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
	esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL);
	ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
	sta_config();
	ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
	wallclock_init();
	ESP_ERROR_CHECK(esp_wifi_start());
	xTaskCreatePinnedToCore(wifi_task, "wifi_mgr", 3072, NULL, PRIO_NET, &task, CORE_NET);
	mdns_start();
}
