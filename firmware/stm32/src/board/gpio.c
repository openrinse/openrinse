#include "board.h"
#include "hw.h"

#define PRIO_DOOR		0

#define PIN(n)			(1u << (n))

#define DOOR_PORT		GPIOB
#define DOOR_PIN		PIN(2)
#define TANK_PIN		PIN(1)		// PA1
#define AUX0_PIN		PIN(6)		// PB6, EXTI in edgecap.c
#define AUX1_PIN		PIN(7)		// PB7, EXTI in edgecap.c
#define UV_DETECT_PIN		PIN(7)		// PF7

// Not connected or function unknown; driven low as by the stock firmware
#define UNUSED_PA		(PIN(5) | PIN(8) | PIN(11))
#define UNUSED_PB		(PIN(3) | PIN(4) | PIN(5) | PIN(10) | PIN(11) | PIN(13) | PIN(14) | PIN(15))
#define UNUSED_PC		(PIN(1) | PIN(2) | PIN(9) | PIN(10) | PIN(11) | PIN(12) | PIN(13) | PIN(14) | PIN(15))
#define UNUSED_PD		PIN(2)

// Stock debug UART USART2 PA2/PA3, connection unknown: input with pull-down
#define UNUSED_IN_PA		(PIN(2) | PIN(3))

struct out_pin {
	GPIO_TypeDef *port;
	uint16_t pins;
};

static const struct out_pin out_pin[HW_OUT_COUNT] = {
	[HW_OUT_HEATER]		= { GPIOC, PIN(4) },
	[HW_OUT_WASH_PUMP]	= { GPIOC, PIN(5) },
	[HW_OUT_DRAIN_PUMP]	= { GPIOC, PIN(3) },
	[HW_OUT_FILL_PUMP]	= { GPIOB, PIN(0) | PIN(12) },
	[HW_OUT_INLET_VALVE]	= { GPIOA, PIN(6) },
	[HW_OUT_DOSE_DETERGENT]	= { GPIOF, PIN(4) },
	[HW_OUT_DOSE_RINSE]	= { GPIOF, PIN(5) },
	[HW_OUT_DOOR_RELEASE]	= { GPIOA, PIN(7) },
	[HW_OUT_UV_LAMP]	= { GPIOF, PIN(6) },
};

static void field2(volatile uint32_t *reg, uint16_t pins, uint32_t val)
{
	uint32_t r = *reg;

	for (unsigned i = 0; i < 16; i++)
		if (pins & PIN(i))
			r = (r & ~(3u << (2 * i))) | (val << (2 * i));
	*reg = r;
}

void board_pins_mode(GPIO_TypeDef *port, uint16_t pins, uint32_t mode)
{
	field2(&port->MODER, pins, mode);
}

void board_pins_pull(GPIO_TypeDef *port, uint16_t pins, uint32_t pull)
{
	field2(&port->PUPDR, pins, pull);
}

void board_pins_af(GPIO_TypeDef *port, uint16_t pins, uint32_t af)
{
	for (unsigned i = 0; i < 16; i++) {
		if (pins & PIN(i)) {
			volatile uint32_t *afr = &port->AFR[i / 8];
			unsigned shift = 4 * (i % 8);

			*afr = (*afr & ~(0xfu << shift)) | (af << shift);
		}
	}
	board_pins_mode(port, pins, PIN_AF);
}

static void outputs_low(GPIO_TypeDef *port, uint16_t pins)
{
	port->BRR = pins;
	board_pins_mode(port, pins, PIN_OUTPUT);
}

static bool door_open(void)
{
	return !(DOOR_PORT->IDR & DOOR_PIN);
}

void board_gpio_init(void)
{
	RCC->AHBENR |= RCC_AHBENR_GPIOAEN | RCC_AHBENR_GPIOBEN | RCC_AHBENR_GPIOCEN | RCC_AHBENR_GPIODEN |
		       RCC_AHBENR_GPIOFEN;
	RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;

	outputs_low(GPIOA, BOARD_OUT_PA | UNUSED_PA);
	outputs_low(GPIOB, BOARD_OUT_PB | UNUSED_PB);
	outputs_low(GPIOC, BOARD_OUT_PC | BOARD_LED_PC | UNUSED_PC);
	outputs_low(GPIOD, UNUSED_PD);
	outputs_low(GPIOF, BOARD_OUT_PF);

	board_pins_pull(DOOR_PORT, DOOR_PIN, PULL_UP);
	board_pins_pull(GPIOA, TANK_PIN, PULL_UP);
	board_pins_mode(GPIOA, UNUSED_IN_PA, PIN_INPUT);
	board_pins_pull(GPIOA, UNUSED_IN_PA, PULL_DOWN);

	SYSCFG->EXTICR[0] = (SYSCFG->EXTICR[0] & ~SYSCFG_EXTICR1_EXTI2) | SYSCFG_EXTICR1_EXTI2_PB;
	EXTI->FTSR |= EXTI_FTSR_TR2;
	EXTI->PR = EXTI_PR_PR2;
	EXTI->IMR |= EXTI_IMR_MR2;
	NVIC_SetPriority(EXTI2_3_IRQn, PRIO_DOOR);
	NVIC_EnableIRQ(EXTI2_3_IRQn);
}

// door_tripped holds the outputs off from the first open edge until the core has seen the door closed for its
// debounce time; a reed contact bounce does not re-enable loads in between.
static volatile bool door_tripped;

void EXTI2_3_IRQHandler(void)
{
	EXTI->PR = EXTI_PR_PR2;
	door_tripped = true;
	board_outputs_off();
}

void hw_door_rearm(void)
{
	uint32_t primask = __get_PRIMASK();

	__disable_irq();
	if (!door_open())
		door_tripped = false;
	__set_PRIMASK(primask);
}

void hw_outputs_apply(uint16_t mask)
{
	uint32_t primask = __get_PRIMASK();

	__disable_irq();
	if (door_open())
		door_tripped = true;
	if (door_tripped)
		mask = 0;
	for (unsigned i = 0; i < HW_OUT_COUNT; i++) {
		const struct out_pin *o = &out_pin[i];

		o->port->BSRR = (mask & HW_OUT_BIT(i)) ? o->pins : (uint32_t)o->pins << 16;
	}
	__set_PRIMASK(primask);
}

uint16_t hw_outputs_state(void)
{
	uint16_t mask = 0;

	for (unsigned i = 0; i < HW_OUT_COUNT; i++)
		if (out_pin[i].port->ODR & out_pin[i].pins)
			mask |= HW_OUT_BIT(i);
	return mask;
}

void hw_inputs_read(struct hw_inputs *in)
{
	uint32_t pb = GPIOB->IDR;

	in->door_open = !(pb & DOOR_PIN);
	in->tank_full = GPIOA->IDR & TANK_PIN;
	in->aux = (pb & AUX0_PIN ? 1 : 0) | (pb & AUX1_PIN ? 2 : 0);
	in->uv_detect_low = !(GPIOF->IDR & UV_DETECT_PIN);
	in->ntc_mv = board_adc_ntc_mv();
}
