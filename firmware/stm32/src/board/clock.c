#include <stdbool.h>

#include "board.h"
#include "hw.h"

#define HSI_HZ			8000000u
#define HSE_START_MS		50	// tSU(HSE) 2 ms typ (DS9773 table 33)
#define PLL_LOCK_MS		2	// tLOCK 200 us max (DS9773 table 38)

#define PRIO_SYSTICK		1

static volatile uint32_t millis;
static volatile enum board_clock clock_source;

void SysTick_Handler(void)
{
	millis++;
}

uint32_t hw_millis(void)
{
	return millis;
}

enum board_clock board_clock_source(void)
{
	return clock_source;
}

uint8_t hw_clock_source(void)
{
	return (uint8_t)clock_source;
}

// Before the SysTick interrupt runs (boot) and inside the NMI (CSS switch), SYSCLK is HSI 8 MHz.
// SysTick then serves as a polled 1 ms timebase.
static void tick_polled_hsi(void)
{
	SysTick->CTRL = 0;
	SysTick->LOAD = HSI_HZ / 1000 - 1;
	SysTick->VAL = 0;
	SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
}

static void tick_start(uint32_t sysclk_hz)
{
	SysTick->CTRL = 0;
	SysTick->LOAD = sysclk_hz / 1000 - 1;
	SysTick->VAL = 0;
	NVIC_SetPriority(SysTick_IRQn, PRIO_SYSTICK);
	SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

static bool wait_polled(volatile uint32_t *reg, uint32_t mask, uint32_t want, uint32_t ms)
{
	uint32_t elapsed = 0;

	(void)SysTick->CTRL;
	while ((*reg & mask) != want) {
		if (SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) {
			millis++;
			if (++elapsed > ms)
				return false;
		}
	}
	return true;
}

bool board_wait_ms(volatile uint32_t *reg, uint32_t mask, uint32_t want, uint32_t ms)
{
	uint32_t start = millis;

	while ((*reg & mask) != want)
		if (millis - start > ms)
			return false;
	return true;
}

void board_delay_us(uint32_t us)
{
	uint32_t reload = SysTick->LOAD + 1;
	uint32_t ticks = us * (reload / 1000u);
	uint32_t last = SysTick->VAL;

	while (ticks) {
		uint32_t now = SysTick->VAL;
		uint32_t d = last >= now ? last - now : last + reload - now;

		if (d >= ticks)
			break;
		ticks -= d;
		last = now;
	}
}

// Called with SYSCLK = HSI
static bool pll_start(uint32_t src_mul)
{
	RCC->CR &= ~RCC_CR_PLLON;
	if (!wait_polled(&RCC->CR, RCC_CR_PLLRDY, 0, PLL_LOCK_MS))
		return false;

	RCC->CFGR2 = 0;
	RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_PLLSRC | RCC_CFGR_PLLXTPRE | RCC_CFGR_PLLMUL)) | src_mul;
	RCC->CR |= RCC_CR_PLLON;
	if (!wait_polled(&RCC->CR, RCC_CR_PLLRDY, RCC_CR_PLLRDY, PLL_LOCK_MS))
		return false;

	// 1 wait state for 24 MHz < SYSCLK <= 48 MHz (RM0360 3.5.1)
	FLASH->ACR = FLASH_ACR_PRFTBE | FLASH_ACR_LATENCY;
	RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
	return wait_polled(&RCC->CFGR, RCC_CFGR_SWS, RCC_CFGR_SWS_PLL, PLL_LOCK_MS);
}

// PLLSRC = HSI/2 is the only HSI path to the PLL on STM32F030x8 (RM0360 7.4.2)
static enum board_clock pll_from_hsi(enum board_clock reason)
{
	return pll_start(RCC_CFGR_PLLSRC_HSI_DIV2 | RCC_CFGR_PLLMUL12) ? reason : BOARD_CLOCK_HSI_8MHZ;
}

static void tick_for_source(void)
{
	tick_start(clock_source == BOARD_CLOCK_HSI_8MHZ ? HSI_HZ : BOARD_SYSCLK_HZ);
}

void board_clock_init(void)
{
	tick_polled_hsi();

	RCC->CR |= RCC_CR_HSEON;
	if (wait_polled(&RCC->CR, RCC_CR_HSERDY, RCC_CR_HSERDY, HSE_START_MS)) {
		// CSS can switch off a failing HSE; RM0360 7.2.1 recommends it whenever HSE is on
		RCC->CR |= RCC_CR_CSSON;
		if (pll_start(RCC_CFGR_PLLSRC_HSE_PREDIV | RCC_CFGR_PLLMUL6)) {
			clock_source = BOARD_CLOCK_HSE;
		} else {
			RCC->CR &= ~(RCC_CR_CSSON | RCC_CR_HSEON);
			clock_source = pll_from_hsi(BOARD_CLOCK_HSI_NO_HSE);
		}
	} else {
		RCC->CR &= ~RCC_CR_HSEON;
		clock_source = pll_from_hsi(BOARD_CLOCK_HSI_NO_HSE);
	}

	tick_for_source();
}

// CSS: on HSE failure the hardware switches SYSCLK to HSI and stops the PLL (RM0360 7.2.7). CSSF must be
// cleared or the NMI repeats. Restore 48 MHz from HSI so that baud rates and timer periods stay valid.
void NMI_Handler(void)
{
	if (!(RCC->CIR & RCC_CIR_CSSF)) {
		Default_Handler();
		return;
	}
	RCC->CIR |= RCC_CIR_CSSC;
	// SYSCLK still from the PLL: the PLL runs from HSI, nothing to restore
	if ((RCC->CFGR & RCC_CFGR_SWS) == RCC_CFGR_SWS_PLL)
		return;
	tick_polled_hsi();
	clock_source = pll_from_hsi(BOARD_CLOCK_HSI_CSS);
	tick_for_source();
}
