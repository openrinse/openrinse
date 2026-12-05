// Firmware board configuration; pins: openrinse_board.h
#pragma once

#include "openrinse_board.h"

#ifdef CONFIG_OPENRINSE_LINK_RS485
#define LINK_UART		RS485_UART
#else
#define LINK_UART		STM_UART
#endif

// Task priorities; link is the highest application priority
#define PRIO_LINK		12
#define PRIO_UI			10
#define PRIO_INPUT		10
#define PRIO_TONE		13	// above LVGL and link: a late wake-up stretches the tone
#define PRIO_CMD		7
#define PRIO_STM32_UPDATE	6
#define PRIO_LOG		5
#define PRIO_SETTINGS		4
#define PRIO_NET		3
// TLS ECC handshake is very slow on this platform, ensure it doesn't starve the watchdog
#define PRIO_TLS		0

#define CORE_APP		1
#define CORE_NET		0
