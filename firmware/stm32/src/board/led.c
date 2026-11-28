#include "board.h"
#include "hw.h"

#define LED_PWM_HZ		1000u

// PWM mode 1: CCR 0 holds the output low, CCR > ARR holds it high (RM0360 14.3.9)
#define PERIOD			HW_LED_FULL
#define PRESCALER		(BOARD_SYSCLK_HZ / (LED_PWM_HZ * PERIOD))

#define OC1_PWM1		(TIM_CCMR1_OC1M_2 | TIM_CCMR1_OC1M_1 | TIM_CCMR1_OC1PE)
#define OC2_PWM1		(TIM_CCMR1_OC2M_2 | TIM_CCMR1_OC2M_1 | TIM_CCMR1_OC2PE)
#define OC3_PWM1		(TIM_CCMR2_OC3M_2 | TIM_CCMR2_OC3M_1 | TIM_CCMR2_OC3PE)

void board_led_init(void)
{
	RCC->APB1ENR |= RCC_APB1ENR_TIM3EN;

	TIM3->CR1 = 0;
	TIM3->PSC = PRESCALER - 1;
	TIM3->ARR = PERIOD - 1;
	TIM3->CCR1 = 0;
	TIM3->CCR2 = 0;
	TIM3->CCR3 = 0;
	TIM3->CCMR1 = OC1_PWM1 | OC2_PWM1;
	TIM3->CCMR2 = OC3_PWM1;
	TIM3->CCER = TIM_CCER_CC1E | TIM_CCER_CC2E | TIM_CCER_CC3E;
	TIM3->EGR = TIM_EGR_UG;
	TIM3->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;

	board_pins_af(GPIOC, BOARD_LED_PC, 0);
}

void hw_led_level(uint8_t r, uint8_t g, uint8_t b)
{
	TIM3->CCR1 = r;
	TIM3->CCR2 = g;
	TIM3->CCR3 = b;
}
