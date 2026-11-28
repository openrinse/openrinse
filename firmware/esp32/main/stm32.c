#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board.h"
#include "stm32.h"

#define NRST_PULSE_MS		100
#define NRST_QUIET_US		10000
#define UART_BUF		1024

static volatile uint32_t nrst_count;
static volatile uint32_t nrst_own;

// Slow open-drain edges on the cable produce bursts; a reset is a low level after at least 10 ms high
static void IRAM_ATTR nrst_isr(void *arg)
{
	static bool was_high = true;
	static int64_t high_since;
	int64_t now = esp_timer_get_time();

	if (gpio_get_level(PIN_STM_NRST)) {
		if (!was_high)
			high_since = now;
		was_high = true;
	} else {
		if (was_high && now - high_since >= NRST_QUIET_US)
			nrst_count++;
		was_high = false;
	}
}

static void uart_setup(uart_port_t u, int tx, int rx, int de, int baud)
{
	uart_config_t cfg = {
		.baud_rate = baud,
		.data_bits = UART_DATA_8_BITS,
		.parity = UART_PARITY_DISABLE,
		.stop_bits = UART_STOP_BITS_1,
		.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
		.source_clk = UART_SCLK_DEFAULT,
	};

	ESP_ERROR_CHECK(uart_driver_install(u, UART_BUF, UART_BUF, 0, NULL, 0));
	ESP_ERROR_CHECK(uart_param_config(u, &cfg));
	ESP_ERROR_CHECK(uart_set_pin(u, tx, rx, de, UART_PIN_NO_CHANGE));
	if (de >= 0)
		ESP_ERROR_CHECK(uart_set_mode(u, UART_MODE_RS485_HALF_DUPLEX));
}

// NRST is driven open drain: the STM32 pulls it low itself on internal resets (RM0360 7.1.2).
// BOOT0 low before anything else, so a reset always starts the application.
void stm32_io_init(void)
{
	gpio_config_t boot0 = {
		.pin_bit_mask = 1ULL << PIN_STM_BOOT0,
		.mode = GPIO_MODE_INPUT_OUTPUT,
	};
	gpio_config_t nrst = {
		.pin_bit_mask = 1ULL << PIN_STM_NRST,
		.mode = GPIO_MODE_INPUT_OUTPUT_OD,
		.pull_up_en = GPIO_PULLUP_ENABLE,
		.intr_type = GPIO_INTR_ANYEDGE,
	};

	gpio_set_level(PIN_STM_BOOT0, 0);
	ESP_ERROR_CHECK(gpio_config(&boot0));
	gpio_set_level(PIN_STM_NRST, 1);
	ESP_ERROR_CHECK(gpio_config(&nrst));
	ESP_ERROR_CHECK(gpio_install_isr_service(0));
	ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_STM_NRST, nrst_isr, NULL));

#ifdef CONFIG_OPENRINSE_LINK_RS485
	uart_setup(RS485_UART, RS485_TX, RS485_RX, RS485_DE, CONFIG_OPENRINSE_LINK_BAUD);
	uart_setup(STM_UART, STM_UART_TX, STM_UART_RX, -1, 115200);
#else
	uart_setup(STM_UART, STM_UART_TX, STM_UART_RX, -1, CONFIG_OPENRINSE_LINK_BAUD);
#endif
}

void stm32_reset(void)
{
	nrst_own++;
	gpio_set_level(PIN_STM_NRST, 0);
	vTaskDelay(pdMS_TO_TICKS(NRST_PULSE_MS));
	gpio_set_level(PIN_STM_NRST, 1);
}

void stm32_boot0(bool high)
{
	gpio_set_level(PIN_STM_BOOT0, high);
}

uint32_t stm32_nrst_count(void)
{
	return nrst_count;
}

uint32_t stm32_nrst_own(void)
{
	return nrst_own;
}
