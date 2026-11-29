#include "ctrl.h"
#include "devtools.h"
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
#ifdef CONFIG_OPENRINSE_DEVTOOLS
	devtools_start();
#endif
}
