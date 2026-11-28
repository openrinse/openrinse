// Board-specific additions to hw.h for the STM32F030R8 power board. Not available in host tests.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "stm32f0xx.h"

#define BOARD_SYSCLK_HZ		48000000u

enum board_clock {
	BOARD_CLOCK_HSE,		// 8 MHz crystal, PLL x6
	BOARD_CLOCK_HSI_NO_HSE,		// HSE did not start at boot: HSI/2, PLL x12
	BOARD_CLOCK_HSI_CSS,		// HSE failed in operation (clock security system): HSI/2, PLL x12
	BOARD_CLOCK_HSI_8MHZ,		// PLL did not lock: HSI 8 MHz, peripheral timing wrong
};

enum board_clock board_clock_source(void);
uint32_t board_link_rx_errors(void);	// framing, noise and parity errors on the link USART since boot

// Board-internal

void board_clock_init(void);
void board_gpio_init(void);
void board_link_init(void);
void board_debug_init(void);
void board_adc_init(void);
void board_buzzer_init(void);
void board_led_init(void);
void board_edgecap_init(void);
void board_eeprom_init(void);
void board_reset_cause_init(void);
void board_watchdog_start(void);
uint16_t board_adc_ntc_mv(void);
void Default_Handler(void);

// Need the SysTick interrupt; not for use in interrupts of higher priority than SysTick
bool board_wait_ms(volatile uint32_t *reg, uint32_t mask, uint32_t want, uint32_t ms);
void board_delay_us(uint32_t us);

enum { PIN_INPUT, PIN_OUTPUT, PIN_AF, PIN_ANALOG };		// GPIOx_MODER
enum { PULL_NONE, PULL_UP, PULL_DOWN };				// GPIOx_PUPDR

void board_pins_mode(GPIO_TypeDef *port, uint16_t pins, uint32_t mode);
void board_pins_pull(GPIO_TypeDef *port, uint16_t pins, uint32_t pull);
void board_pins_af(GPIO_TypeDef *port, uint16_t pins, uint32_t af);

// Output pins per port, used for an immediate all-off from interrupt and fault handlers
#define BOARD_OUT_PA	(GPIO_ODR_6 | GPIO_ODR_7)
#define BOARD_OUT_PB	(GPIO_ODR_0 | GPIO_ODR_12)
#define BOARD_OUT_PC	(GPIO_ODR_3 | GPIO_ODR_4 | GPIO_ODR_5)
#define BOARD_OUT_PF	(GPIO_ODR_4 | GPIO_ODR_5 | GPIO_ODR_6)

static inline void board_outputs_off(void)
{
	GPIOA->BRR = BOARD_OUT_PA;
	GPIOB->BRR = BOARD_OUT_PB;
	GPIOC->BRR = BOARD_OUT_PC;
	GPIOF->BRR = BOARD_OUT_PF;
}

// Interior RGB LED PC6..PC8: GPIO output low until board_led_init()
#define BOARD_LED_PC	(GPIO_ODR_6 | GPIO_ODR_7 | GPIO_ODR_8)

// LED red at full level via GPIO, independent of TIM3; for fault handlers
static inline void board_led_fault(void)
{
	GPIOC->BSRR = GPIO_BSRR_BS_6 | GPIO_BSRR_BR_7 | GPIO_BSRR_BR_8;
	GPIOC->MODER = (GPIOC->MODER & ~(GPIO_MODER_MODER6 | GPIO_MODER_MODER7 | GPIO_MODER_MODER8)) |
		       GPIO_MODER_MODER6_0 | GPIO_MODER_MODER7_0 | GPIO_MODER_MODER8_0;
}
