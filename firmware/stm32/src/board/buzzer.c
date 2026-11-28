#include "board.h"
#include "hw.h"

#define PB1			(1u << 1)

#define TIMER_HZ		1000000u	// TIM14 clock = PCLK = 48 MHz (APB prescaler 1) / 48
#define MIN_HZ			(TIMER_HZ / 65536u + 1u)

#define OC1M_FORCE_LOW		TIM_CCMR1_OC1M_2
#define OC1M_PWM1		(TIM_CCMR1_OC1M_2 | TIM_CCMR1_OC1M_1)

static uint16_t current_hz;

void board_buzzer_init(void)
{
	RCC->APB1ENR |= RCC_APB1ENR_TIM14EN;

	TIM14->CR1 = 0;
	TIM14->PSC = BOARD_SYSCLK_HZ / TIMER_HZ - 1;
	TIM14->CCMR1 = OC1M_FORCE_LOW;
	TIM14->CCER = TIM_CCER_CC1E;

	board_pins_af(GPIOB, PB1, 0);
}

void hw_buzzer(uint16_t hz)
{
	if (hz < MIN_HZ)
		hz = 0;
	if (hz == current_hz)
		return;
	current_hz = hz;

	if (!hz) {
		TIM14->CCMR1 = OC1M_FORCE_LOW;
		TIM14->CR1 = 0;
		return;
	}

	uint32_t period = TIMER_HZ / hz;

	TIM14->ARR = period - 1;
	TIM14->CCR1 = period / 2;
	TIM14->CCMR1 = OC1M_PWM1 | TIM_CCMR1_OC1PE;
	TIM14->EGR = TIM_EGR_UG;
	TIM14->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
}
