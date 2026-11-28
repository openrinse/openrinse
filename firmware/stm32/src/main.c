#include "core.h"
#include "hw.h"

int main(void)
{
	hw_init();
	core_init();
	for (;;) {
		core_poll();
		if (core_alive())
			hw_watchdog_kick();
	}
}
