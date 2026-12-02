#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "openrinse_board.h"
#include "stm32_boot.h"
#include "stm.h"

#define NRST_PULSE_MS		100
#define NRST_QUIET_US		10000
#define UART_BUF		1024

static volatile uint32_t nrst_count;

// As in the firmware (main/stm32.c): slow open-drain edges on the cable produce bursts; a reset is a low level
// after at least 10 ms high
static void nrst_isr(void *arg)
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

static void boot0(bool high)
{
	gpio_set_level(PIN_STM_BOOT0, high);
}

static void reset(void)
{
	gpio_set_level(PIN_STM_NRST, 0);
	vTaskDelay(pdMS_TO_TICKS(NRST_PULSE_MS));
	gpio_set_level(PIN_STM_NRST, 1);
}

// NRST open drain: the STM32 pulls it low itself on internal resets (RM0360 7.1.2)
void stm_init(void)
{
	static const struct stm32_boot_io io = {
		.uart = STM_UART,
		.boot0 = boot0,
		.reset = reset,
	};
	gpio_config_t boot0_cfg = {
		.pin_bit_mask = 1ULL << PIN_STM_BOOT0,
		.mode = GPIO_MODE_INPUT_OUTPUT,
	};
	gpio_config_t nrst_cfg = {
		.pin_bit_mask = 1ULL << PIN_STM_NRST,
		.mode = GPIO_MODE_INPUT_OUTPUT_OD,
		.pull_up_en = GPIO_PULLUP_ENABLE,
		.intr_type = GPIO_INTR_ANYEDGE,
	};
	uart_config_t uart_cfg = {
		.baud_rate = STM32_BOOT_BAUD,
		.data_bits = UART_DATA_8_BITS,
		.parity = UART_PARITY_EVEN,
		.stop_bits = UART_STOP_BITS_1,
		.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
		.source_clk = UART_SCLK_DEFAULT,
	};

	gpio_set_level(PIN_STM_BOOT0, 0);
	ESP_ERROR_CHECK(gpio_config(&boot0_cfg));
	gpio_set_level(PIN_STM_NRST, 1);
	ESP_ERROR_CHECK(gpio_config(&nrst_cfg));
	ESP_ERROR_CHECK(gpio_install_isr_service(0));
	ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_STM_NRST, nrst_isr, NULL));

	ESP_ERROR_CHECK(uart_driver_install(STM_UART, UART_BUF, 0, 0, NULL, 0));
	ESP_ERROR_CHECK(uart_param_config(STM_UART, &uart_cfg));
	ESP_ERROR_CHECK(uart_set_pin(STM_UART, STM_UART_TX, STM_UART_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
	stm32_boot_init(&io);
}

void stm_run(void)
{
	boot0(false);
	reset();
}

uint32_t stm_nrst_count(void)
{
	return nrst_count;
}

bool stm_nrst_high(void)
{
	return gpio_get_level(PIN_STM_NRST);
}
