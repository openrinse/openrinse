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

static void sync_cb(struct timeval *tv)
{
	if (!synced)
		evlog_esp(EV_TIME_SYNC, (uint32_t)tv->tv_sec, 0);
	synced = true;
}

void wallclock_start(void)
{
	esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_OPENRINSE_NTP_SERVER);

	wallclock_tz_apply(config_tz());
	cfg.sync_cb = sync_cb;
	if (esp_netif_sntp_init(&cfg) != ESP_OK)
		ESP_LOGE(TAG, "SNTP not started");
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

	if (n == 0 || n > WALLCLOCK_TZ_MAX)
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
