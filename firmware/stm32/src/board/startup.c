#include <stdint.h>
#include <string.h>

#include "board.h"

typedef void (*handler_t)(void);

extern uint32_t _estack[], _sidata[], _sdata[], _edata[], _sbss[], _ebss[];

int main(void);

void Reset_Handler(void);
void Default_Handler(void);

#define WEAK_DEFAULT __attribute__((weak, alias("Default_Handler")))

void NMI_Handler(void) WEAK_DEFAULT;
void HardFault_Handler(void) WEAK_DEFAULT;
void SVC_Handler(void) WEAK_DEFAULT;
void PendSV_Handler(void) WEAK_DEFAULT;
void SysTick_Handler(void) WEAK_DEFAULT;
void WWDG_IRQHandler(void) WEAK_DEFAULT;
void RTC_IRQHandler(void) WEAK_DEFAULT;
void FLASH_IRQHandler(void) WEAK_DEFAULT;
void RCC_IRQHandler(void) WEAK_DEFAULT;
void EXTI0_1_IRQHandler(void) WEAK_DEFAULT;
void EXTI2_3_IRQHandler(void) WEAK_DEFAULT;
void EXTI4_15_IRQHandler(void) WEAK_DEFAULT;
void DMA1_Channel1_IRQHandler(void) WEAK_DEFAULT;
void DMA1_Channel2_3_IRQHandler(void) WEAK_DEFAULT;
void DMA1_Channel4_5_IRQHandler(void) WEAK_DEFAULT;
void ADC1_IRQHandler(void) WEAK_DEFAULT;
void TIM1_BRK_UP_TRG_COM_IRQHandler(void) WEAK_DEFAULT;
void TIM1_CC_IRQHandler(void) WEAK_DEFAULT;
void TIM3_IRQHandler(void) WEAK_DEFAULT;
void TIM6_IRQHandler(void) WEAK_DEFAULT;
void TIM14_IRQHandler(void) WEAK_DEFAULT;
void TIM15_IRQHandler(void) WEAK_DEFAULT;
void TIM16_IRQHandler(void) WEAK_DEFAULT;
void TIM17_IRQHandler(void) WEAK_DEFAULT;
void I2C1_IRQHandler(void) WEAK_DEFAULT;
void I2C2_IRQHandler(void) WEAK_DEFAULT;
void SPI1_IRQHandler(void) WEAK_DEFAULT;
void SPI2_IRQHandler(void) WEAK_DEFAULT;
void USART1_IRQHandler(void) WEAK_DEFAULT;
void USART2_IRQHandler(void) WEAK_DEFAULT;

// RM0360 table 31 (vector table), STM32F030x8
__attribute__((section(".isr_vector"), used))
static const struct {
	uint32_t *initial_sp;
	handler_t handler[15 + 29];
} vector_table = {
	.initial_sp = _estack,
	.handler = {
		Reset_Handler,
		NMI_Handler,
		HardFault_Handler,
		0, 0, 0, 0, 0, 0, 0,
		SVC_Handler,
		0, 0,
		PendSV_Handler,
		SysTick_Handler,

		WWDG_IRQHandler,
		0,
		RTC_IRQHandler,
		FLASH_IRQHandler,
		RCC_IRQHandler,
		EXTI0_1_IRQHandler,
		EXTI2_3_IRQHandler,
		EXTI4_15_IRQHandler,
		0,
		DMA1_Channel1_IRQHandler,
		DMA1_Channel2_3_IRQHandler,
		DMA1_Channel4_5_IRQHandler,
		ADC1_IRQHandler,
		TIM1_BRK_UP_TRG_COM_IRQHandler,
		TIM1_CC_IRQHandler,
		0,
		TIM3_IRQHandler,
		TIM6_IRQHandler,
		0,
		TIM14_IRQHandler,
		TIM15_IRQHandler,
		TIM16_IRQHandler,
		TIM17_IRQHandler,
		I2C1_IRQHandler,
		I2C2_IRQHandler,
		SPI1_IRQHandler,
		SPI2_IRQHandler,
		USART1_IRQHandler,
		USART2_IRQHandler,
	},
};

void Reset_Handler(void)
{
	memcpy(_sdata, _sidata, (size_t)((char *)_edata - (char *)_sdata));
	memset(_sbss, 0, (size_t)((char *)_ebss - (char *)_sbss));
	main();
	for (;;)
		;
}

// Fault: all loads off, LED red, reset by the IWDG. Writing the start key is harmless if the IWDG already
// runs and ensures the reset if the fault occurs before hw_init() started it.
void Default_Handler(void)
{
	__disable_irq();
	RCC->AHBENR |= RCC_AHBENR_GPIOAEN | RCC_AHBENR_GPIOBEN | RCC_AHBENR_GPIOCEN | RCC_AHBENR_GPIOFEN;
	board_outputs_off();
	board_led_fault();
	IWDG->KR = 0xCCCC;
	for (;;)
		;
}
