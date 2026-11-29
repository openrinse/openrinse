#include "ctrl.h"
#include "devtools.h"
#include "net.h"
#include "web.h"
#include "wifi.h"

void net_start(void)
{
	wifi_start();
	web_start();
	ctrl_start();
#ifdef CONFIG_OPENRINSE_DEVTOOLS
	devtools_start();
#endif
}
