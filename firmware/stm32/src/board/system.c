#include "board.h"
#include "hw.h"

#define IWDG_KEY_START		0xCCCCu
#define IWDG_KEY_ACCESS		0x5555u
#define IWDG_KEY_RELOAD		0xAAAAu

// LSI 40 kHz typ / 8 = 5 kHz, 2500 counts = 500 ms (400..667 ms for LSI 30..50 kHz, DS9773 table 37)
#define IWDG_PR_DIV8		1u
#define IWDG_RELOAD		(2500u - 1u)

static enum hw_reset_cause reset_cause;

// Internal resets also drive NRST and set PINRSTF (RM0360 7.1.2), so it is checked last
void board_reset_cause_init(void)
{
	uint32_t csr = RCC->CSR;

	if (csr & RCC_CSR_IWDGRSTF)
		reset_cause = HW_RESET_IWDG;
	else if (csr & RCC_CSR_WWDGRSTF)
		reset_cause = HW_RESET_WWDG;
	else if (csr & RCC_CSR_SFTRSTF)
		reset_cause = HW_RESET_SOFTWARE;
	else if (csr & RCC_CSR_LPWRRSTF)
		reset_cause = HW_RESET_LOW_POWER;
	else if (csr & RCC_CSR_OBLRSTF)
		reset_cause = HW_RESET_OPTION_LOAD;
	else if (csr & (RCC_CSR_PORRSTF | RCC_CSR_V18PWRRSTF))
		reset_cause = HW_RESET_POWER_ON;
	else if (csr & RCC_CSR_PINRSTF)
		reset_cause = HW_RESET_PIN;
	else
		reset_cause = HW_RESET_UNKNOWN;

	RCC->CSR |= RCC_CSR_RMVF;
}

enum hw_reset_cause hw_reset_cause(void)
{
	return reset_cause;
}

uint16_t hw_mcu_id(void)
{
	RCC->APB2ENR |= RCC_APB2ENR_DBGMCUEN;
	return (uint16_t)(DBGMCU->IDCODE & DBGMCU_IDCODE_DEV_ID_Msk);
}

uint16_t hw_flash_kb(void)
{
	return *(const volatile uint16_t *)FLASHSIZE_BASE;
}

// Sequence per RM0360 19.3.2; PCLK 48 MHz > 2 x LSI as required by ES0219 2.6.4/2.6.5
void board_watchdog_start(void)
{
	IWDG->KR = IWDG_KEY_START;
	IWDG->KR = IWDG_KEY_ACCESS;
	IWDG->PR = IWDG_PR_DIV8;
	IWDG->RLR = IWDG_RELOAD;
	board_wait_ms(&IWDG->SR, IWDG_SR_PVU | IWDG_SR_RVU, 0, 10);
	IWDG->KR = IWDG_KEY_RELOAD;
}

void hw_watchdog_kick(void)
{
	IWDG->KR = IWDG_KEY_RELOAD;
}


void hw_init(void)
{
	board_reset_cause_init();
	board_gpio_init();
	board_clock_init();
	board_watchdog_start();
	board_link_init();
	board_debug_init();
	board_adc_init();
	board_buzzer_init();
	board_led_init();
	board_edgecap_init();
	board_eeprom_init();
}
