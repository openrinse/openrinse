#include <stddef.h>

#include "board.h"
#include "hw.h"

#define PRIO_EDGE		2
#define PRIO_TIMEBASE		3	// not above PRIO_EDGE: micros_locked() in the EXTI handler

#define TIMER_HZ		1000000u	// TIM6 clock = PCLK = 48 MHz (APB prescaler 1) / 48
#define WINDOW_US		400000u	// covers the dosing motor coast-down
#define BURST_MAX		50u	// edges per ms; above, EXTI 6/7 stay masked until the next switch

#define DET			(1u << 6)	// PB6: detergent pump sense
#define RINSE			(1u << 7)	// PB7: rinse-aid pump sense
#define LINES			(DET | RINSE)	// EXTI line n = pin n

struct pump {
	bool running;
	uint32_t t_on;
	bool window;
	bool storm;
	uint32_t t_off;
	struct hw_coast c;
};

static struct pump pump[2];
static struct hw_coast coast_res[2];
static volatile uint8_t coast_ready;
static volatile uint32_t overflows;
static uint32_t burst_ms;
static uint32_t burst;
static bool masked;

// Caller blocks the TIM6 interrupt
static uint32_t micros_locked(void)
{
	uint32_t hi = overflows;
	uint32_t cnt = TIM6->CNT;

	if ((TIM6->SR & TIM_SR_UIF) && cnt < 0x8000u)
		hi++;
	return hi << 16 | cnt;
}

void board_edgecap_init(void)
{
	RCC->APB1ENR |= RCC_APB1ENR_TIM6EN;

	// URS: the UG that loads PSC does not set UIF (RM0360 15.4.1)
	TIM6->CR1 = TIM_CR1_URS;
	TIM6->PSC = BOARD_SYSCLK_HZ / TIMER_HZ - 1;
	TIM6->ARR = 0xffff;
	TIM6->EGR = TIM_EGR_UG;
	TIM6->SR = 0;
	TIM6->DIER = TIM_DIER_UIE;
	NVIC_SetPriority(TIM6_IRQn, PRIO_TIMEBASE);
	NVIC_EnableIRQ(TIM6_IRQn);
	TIM6->CR1 = TIM_CR1_URS | TIM_CR1_CEN;

	SYSCFG->EXTICR[1] = (SYSCFG->EXTICR[1] & ~(SYSCFG_EXTICR2_EXTI6 | SYSCFG_EXTICR2_EXTI7)) |
			    SYSCFG_EXTICR2_EXTI6_PB | SYSCFG_EXTICR2_EXTI7_PB;
	EXTI->RTSR |= LINES;
	EXTI->FTSR |= LINES;
	EXTI->PR = LINES;
	EXTI->IMR |= LINES;
	NVIC_SetPriority(EXTI4_15_IRQn, PRIO_EDGE);
	NVIC_EnableIRQ(EXTI4_15_IRQn);
}

// Interrupts disabled
static void window_end(unsigned p, bool cut)
{
	struct pump *pu = &pump[p];

	pu->c.incomplete = cut || pu->storm;
	coast_res[p] = pu->c;
	coast_ready |= (uint8_t)(1u << p);
	pu->window = false;
}

static void edge(uint32_t t, unsigned p)
{
	struct pump *pu = &pump[p];
	uint32_t dt = t - pu->t_off;

	if (pu->window && dt > HW_COAST_MIN_US && dt <= WINDOW_US) {
		pu->c.edges++;
		pu->c.last_us = dt;
	}
}

void EXTI4_15_IRQHandler(void)
{
	uint32_t t = micros_locked();
	uint32_t pr = EXTI->PR & LINES;
	uint32_t ms = hw_millis();

	EXTI->PR = pr;
	if (pr & DET)
		edge(t, 0);
	if (pr & RINSE)
		edge(t, 1);

	if (ms != burst_ms) {
		burst_ms = ms;
		burst = 0;
	}
	if (++burst > BURST_MAX) {
		EXTI->IMR &= ~LINES;
		masked = true;
		pump[0].storm = pump[0].window;
		pump[1].storm = pump[1].window;
	}
}

void hw_dose_switching(enum hw_output out, bool on)
{
	uint32_t primask = __get_PRIMASK();
	struct pump *pu;
	uint32_t t;
	unsigned p;

	if (out != HW_OUT_DOSE_DETERGENT && out != HW_OUT_DOSE_RINSE)
		return;
	p = out == HW_OUT_DOSE_RINSE;
	pu = &pump[p];

	__disable_irq();
	t = micros_locked();
	if (pu->window)
		window_end(p, true);
	if (!on && pu->running && t - pu->t_on >= HW_COAST_RUN_MIN_MS * 1000u) {
		pu->window = true;
		pu->storm = false;
		pu->t_off = t;
		pu->c = (struct hw_coast){ 0 };
	}
	pu->running = on;
	pu->t_on = t;
	if (masked) {
		masked = false;
		EXTI->PR = LINES;
		EXTI->IMR |= LINES;
	}
	__set_PRIMASK(primask);
}

bool hw_coast_take(unsigned pump_id, struct hw_coast *c)
{
	bool ready;

	NVIC_DisableIRQ(TIM6_IRQn);
	ready = coast_ready & (1u << pump_id);
	if (ready) {
		*c = coast_res[pump_id];
		coast_ready &= (uint8_t)~(1u << pump_id);
	}
	NVIC_EnableIRQ(TIM6_IRQn);
	return ready;
}

// Window end is checked at each overflow (65.5 ms)
void TIM6_IRQHandler(void)
{
	uint32_t now;

	__disable_irq();
	TIM6->SR = ~TIM_SR_UIF;
	overflows++;
	now = micros_locked();
	for (unsigned p = 0; p < 2; p++)
		if (pump[p].window && now - pump[p].t_off > WINDOW_US)
			window_end(p, false);
	__enable_irq();
}
