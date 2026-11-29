// Display board pin assignment: docs/hardware.md
#pragma once

#include "driver/uart.h"

#define PIN_AMP			2	// audio amplifier enable on older revisions; piezo disc on rev 2.4
#define PIN_LCD_BL		4
#define PIN_LCD_CS		13
#define PIN_KEY_LED		14
#define PIN_LCD_DC		15
#define PIN_LCD_SCLK		16
#define PIN_STM_NRST		17	// also display reset
#define PIN_LCD_MOSI		18
#define PIN_TONE		25
#define PIN_BTN_PREV		32
#define PIN_STM_BOOT0		33
#define PIN_BTN_NEXT		34
#define PIN_BTN_OK		35

#define TOUCH_CHAN		7	// T7, GPIO27

#define STM_UART		UART_NUM_1	// direct pair: ROM bootloader, default link
#define STM_UART_TX		21
#define STM_UART_RX		26

#define RS485_UART		UART_NUM_2
#define RS485_TX		23
#define RS485_RX		22
#define RS485_DE		5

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

#define CORE_APP		1
#define CORE_NET		0
