#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"

#include "config.h"
#include "evlog.h"
#include "wallclock.h"

static const char *TAG = "time";

static volatile bool synced;
static bool started;
static char server[CONFIG_STR_MAX + 1];

static void sync_cb(struct timeval *tv)
{
	if (!synced)
		evlog_esp(EV_TIME_SYNC, (uint32_t)tv->tv_sec, 0);
	synced = true;
}

// The DHCP NTP option is only accepted if requested before the first lease
void wallclock_init(void)
{
	esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(0, {});

	wallclock_tz_apply(config_str(CONFIG_TZ));
	strcpy(server, config_str(CONFIG_NTP));
	if (server[0]) {
		cfg.num_of_servers = 1;
		cfg.servers[0] = server;
	} else {
		cfg.server_from_dhcp = true;
	}
	cfg.start = false;
	cfg.sync_cb = sync_cb;
	if (esp_netif_sntp_init(&cfg) != ESP_OK)
		ESP_LOGE(TAG, "SNTP init failed");
}

void wallclock_net_up(void)
{
	if (started)
		return;
	started = esp_netif_sntp_start() == ESP_OK;
	ESP_LOGI(TAG, "SNTP %s, server %s", started ? "started" : "not started", server[0] ? server : "from DHCP");
}

bool wallclock_server_valid(const char *s)
{
	size_t n = strlen(s);

	if (n > CONFIG_STR_MAX)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-:", s[i]))
			return false;
	return true;
}

bool wallclock_valid(void)
{
	return synced;
}

bool wallclock_local(time_t t, struct tm *tm)
{
	if (!synced)
		return false;
	localtime_r(&t, tm);
	return true;
}

// Character set check only; newlib falls back to UTC for strings it cannot parse
bool wallclock_tz_valid(const char *tz)
{
	size_t n = strlen(tz);

	if (n == 0 || n > CONFIG_STR_MAX)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-,./:<>", tz[i]))
			return false;
	return true;
}

void wallclock_tz_apply(const char *tz)
{
	setenv("TZ", tz, 1);
	tzset();
}
