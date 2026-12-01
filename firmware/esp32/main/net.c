#include "ctrl.h"
#include "mqtt.h"
#include "net.h"
#include "portal.h"
#include "update.h"
#include "web.h"
#include "wifi.h"

void net_start(void)
{
	wifi_start();
	web_start();
	update_start();
	portal_register();
	ctrl_start();
	mqtt_start();
}
