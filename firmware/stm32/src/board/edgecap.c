#include <stddef.h>

#include "board.h"
#include "hw.h"

#define PRIO_EDGE		2
#define PRIO_TIMEBASE		3	// not above PRIO_EDGE: micros_locked() in the EXTI handler

#define TIMER_HZ		1000000u	// TIM6 clock = PCLK = 48 MHz (APB prescaler 1) / 48
#define WINDOW_US		400000u	// covers the dosing motor coast-down
#define WINDOW_EDGES		128u
#define SLOTS			2u
#define BURST_MAX		50u	// edges per ms; above, EXTI 6/7 stay masked until the next switch

#define DET			(1u << 6)	// PB6: detergent pump sense
#define RINSE			(1u << 7)	// PB7: rinse-aid pump sense
#define LINES			(DET | RINSE)	// EXTI line n = pin n

// Edge entry: time since command [us], pin, level after the edge
#define E_TIME			0x00ffffffu
#define E_RINSE			(1u << 24)
#define E_HIGH			(1u << 25)

enum { SLOT_FREE, SLOT_CAPTURE, SLOT_DONE };

struct slot {
	volatile uint8_t state;
	uint8_t pump;
	bool on;
	bool cut;
	bool storm;
	bool run_storm;
	uint8_t n;
	uint8_t levels;
	uint16_t lost;
	uint32_t t0;
	uint32_t run_us;
	uint32_t run_edges;
	uint32_t e[WINDOW_EDGES];
};

struct pump {
	bool running;
	bool storm;
	uint32_t t_on;
	uint32_t edges;
};

static const char *const pump_name[2] = { "det", "rinse" };

static struct slot slot[SLOTS];
static struct hw_coast coast_res[2];
static volatile uint8_t coast_ready;
static struct pump pump[2];
static volatile uint32_t overflows;
static uint32_t dropped;
static uint32_t burst_ms;
static uint32_t burst;
static bool masked;

static char line[64];
static size_t line_len;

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

static void edge(uint32_t t, unsigned p, bool high)
{
	uint32_t entry = (p ? E_RINSE : 0) | (high ? E_HIGH : 0);

	if (pump[p].running)
		pump[p].edges++;
	for (unsigned i = 0; i < SLOTS; i++) {
		struct slot *s = &slot[i];
		uint32_t dt = t - s->t0;

		if (s->state != SLOT_CAPTURE || dt > WINDOW_US)
			continue;
		if (s->n < WINDOW_EDGES)
			s->e[s->n++] = entry | dt;
		else
			s->lost++;
	}
}

static void storm(void)
{
	EXTI->IMR &= ~LINES;
	masked = true;
	for (unsigned i = 0; i < SLOTS; i++)
		if (slot[i].state == SLOT_CAPTURE)
			slot[i].storm = true;
	for (unsigned p = 0; p < 2; p++)
		if (pump[p].running)
			pump[p].storm = true;
}

void EXTI4_15_IRQHandler(void)
{
	uint32_t t = micros_locked();
	uint32_t pr = EXTI->PR & LINES;
	uint32_t idr = GPIOB->IDR;
	uint32_t ms = hw_millis();

	EXTI->PR = pr;
	if (pr & DET)
		edge(t, 0, idr & DET);
	if (pr & RINSE)
		edge(t, 1, idr & RINSE);

	if (ms != burst_ms) {
		burst_ms = ms;
		burst = 0;
	}
	if (++burst > BURST_MAX)
		storm();
}

void hw_dose_switching(enum hw_output out, bool on)
{
	uint32_t primask = __get_PRIMASK();
	struct slot *s = NULL;
	struct pump *pu;
	unsigned p;
	uint32_t t;

	if (out != HW_OUT_DOSE_DETERGENT && out != HW_OUT_DOSE_RINSE)
		return;
	p = out == HW_OUT_DOSE_RINSE;
	pu = &pump[p];

	__disable_irq();
	t = micros_locked();
	for (unsigned i = 0; i < SLOTS; i++) {
		if (slot[i].state == SLOT_CAPTURE && slot[i].pump == p) {
			slot[i].cut = true;
			slot[i].state = SLOT_DONE;
		}
		if (slot[i].state == SLOT_FREE && !s)
			s = &slot[i];
	}
	if (s) {
		uint32_t idr = GPIOB->IDR;

		s->pump = (uint8_t)p;
		s->on = on;
		s->cut = false;
		s->storm = false;
		s->run_storm = pu->storm;
		s->n = 0;
		s->lost = 0;
		s->levels = (idr & DET ? 1 : 0) | (idr & RINSE ? 2 : 0);
		s->t0 = t;
		s->run_us = on || !pu->running ? 0 : t - pu->t_on;
		s->run_edges = pu->edges;
		s->state = SLOT_CAPTURE;
	} else {
		dropped++;
	}
	pu->running = on;
	pu->storm = false;
	pu->t_on = t;
	pu->edges = 0;
	if (masked) {
		masked = false;
		EXTI->PR = LINES;
		EXTI->IMR |= LINES;
	}
	__set_PRIMASK(primask);
}

static void flush(void)
{
	hw_debug_write(line, line_len);
	line_len = 0;
}

static void put_str(const char *str)
{
	while (*str) {
		if (line_len == sizeof(line))
			flush();
		line[line_len++] = *str++;
	}
}

static void put_u32(uint32_t v)
{
	char buf[11];
	char *d = &buf[sizeof(buf) - 1];

	*d = 0;
	do {
		*--d = (char)('0' + v % 10u);
		v /= 10u;
	} while (v);
	put_str(d);
}

static void put_field(const char *name, uint32_t v)
{
	put_str(name);
	put_u32(v);
}

// One line per window, e.g.
// dose det on t=81234567 det=1 rinse=1 n=2: d:0@8123 d:1@8200
// Off lines add run_ms and run_edges: edges on the pump's own input while it was on.
static void print(const struct slot *s)
{
	put_str("dose ");
	put_str(pump_name[s->pump]);
	put_str(s->on ? " on" : " off");
	put_field(" t=", s->t0);
	put_field(" det=", s->levels & 1);
	put_field(" rinse=", s->levels >> 1);
	if (!s->on && s->run_us) {
		put_field(" run_ms=", s->run_us / 1000u);
		put_field(" run_edges=", s->run_edges);
		if (s->run_storm)
			put_str(" run_storm");
	}
	put_field(" n=", s->n);
	if (s->lost)
		put_field(" lost=", s->lost);
	if (s->cut)
		put_str(" cut");
	if (s->storm)
		put_str(" storm");
	if (dropped) {
		put_field(" dropped=", dropped);
		dropped = 0;
	}
	put_str(":");
	for (unsigned i = 0; i < s->n; i++) {
		uint32_t e = s->e[i];

		put_str(e & E_RINSE ? " r:" : " d:");
		put_str(e & E_HIGH ? "1@" : "0@");
		put_u32(e & E_TIME);
	}
	put_str("\r\n");
	flush();
}

static void coast(const struct slot *s)
{
	struct hw_coast *c = &coast_res[s->pump];
	uint32_t own = s->pump ? E_RINSE : 0;

	if (s->on || s->run_us < HW_COAST_RUN_MIN_MS * 1000u)
		return;
	c->edges = 0;
	c->last_us = 0;
	c->incomplete = s->cut || s->storm;
	for (unsigned i = 0; i < s->n; i++) {
		uint32_t t = s->e[i] & E_TIME;

		if ((s->e[i] & E_RINSE) == own && t > HW_COAST_MIN_US) {
			c->edges++;
			c->last_us = t;
		}
	}
	coast_ready |= (uint8_t)(1u << s->pump);
}

bool hw_coast_take(unsigned pump, struct hw_coast *c)
{
	bool ready;

	NVIC_DisableIRQ(TIM6_IRQn);
	ready = coast_ready & (1u << pump);
	if (ready) {
		*c = coast_res[pump];
		coast_ready &= (uint8_t)~(1u << pump);
	}
	NVIC_EnableIRQ(TIM6_IRQn);
	return ready;
}

// Window end is checked at each overflow (65.5 ms). One line per overflow: the debug UART interrupt has the same
// priority, so the buffer does not drain while a line is formatted.
void TIM6_IRQHandler(void)
{
	uint32_t now;

	__disable_irq();
	TIM6->SR = ~TIM_SR_UIF;
	overflows++;
	now = micros_locked();
	for (unsigned i = 0; i < SLOTS; i++)
		if (slot[i].state == SLOT_CAPTURE && now - slot[i].t0 > WINDOW_US)
			slot[i].state = SLOT_DONE;
	__enable_irq();

	for (unsigned i = 0; i < SLOTS; i++) {
		if (slot[i].state == SLOT_DONE) {
			coast(&slot[i]);
			print(&slot[i]);
			slot[i].state = SLOT_FREE;
			break;
		}
	}
}
