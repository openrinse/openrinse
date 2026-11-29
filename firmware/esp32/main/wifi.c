// Wi-Fi station
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"

#include "app.h"
#include "secrets.h"
#include "wallclock.h"
#include "wifi.h"

static const char *TAG = "wifi";

// ---- Wi-Fi ----

static volatile uint32_t ip_addr;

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

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
		if (ip_addr) {
			ip_addr = 0;
			app_changed();
		}
		esp_wifi_connect();
	} else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
		ip_event_got_ip_t *e = data;

		ip_addr = e->ip_info.ip.addr;
		app_changed();
		ESP_LOGI(TAG, "ip " IPSTR, IP2STR(&e->ip_info.ip));
		wallclock_net_up();
	}
}

void wifi_start(void)
{
	wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
	wifi_config_t cfg = { 0 };
	esp_netif_t *netif;

	ESP_ERROR_CHECK(esp_netif_init());
	ESP_ERROR_CHECK(esp_event_loop_create_default());
	netif = esp_netif_create_default_wifi_sta();
	esp_netif_set_hostname(netif, CONFIG_OPENRINSE_HOSTNAME);
	ESP_ERROR_CHECK(esp_wifi_init(&init));
	esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
	esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL);
	strncpy((char *)cfg.sta.ssid, WIFI_SSID, sizeof(cfg.sta.ssid));
	strncpy((char *)cfg.sta.password, WIFI_PASS, sizeof(cfg.sta.password));
	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
	ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
	ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
	wallclock_init();
	ESP_ERROR_CHECK(esp_wifi_start());
}
