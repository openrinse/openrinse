#include <string.h>

#include "board.h"
#include "hw.h"

#ifndef OPENRINSE_LINK_BAUD
#define OPENRINSE_LINK_BAUD	115200u
#endif
#ifndef OPENRINSE_LINK_RS485
#define OPENRINSE_LINK_RS485	0
#endif
#define DEBUG_BAUD		115200u
#define BRR(baud)		((BOARD_SYSCLK_HZ + (baud) / 2) / (baud))	// PCLK = SYSCLK, oversampling 16

// DE assertion and deassertion time in 1/16 bit units (RM0360 23.7.1): one bit time each
#define DE_TIME			16u

#define LINK_RX_SIZE		256u
#define LINK_TX_SIZE		256u
#define DEBUG_SIZE		2048u	// one dosing pump sense capture line, up to about 1.5 KB

#define PRIO_DEBUG		3

// DS9773 table 12, all AF1
#define PA9			(1u << 9)	// USART1_TX, RS485 transceiver
#define PA10			(1u << 10)	// USART1_RX
#define PA12			(1u << 12)	// USART1_DE
#define PA14			(1u << 14)	// USART2_TX (F030x8 only), cable to display board GPIO26
#define PA15			(1u << 15)	// USART2_RX, cable to display board GPIO21

// DMA channels with SYSCFG_CFGR1 USART1 remap bits cleared (RM0360 table 26)
#if OPENRINSE_LINK_RS485
#define LINK_USART		USART1
#define LINK_TX_DMA		DMA1_Channel2
#define LINK_RX_DMA		DMA1_Channel3
#define LINK_TX_DMA_FLAGS	(DMA_IFCR_CTCIF2 | DMA_IFCR_CHTIF2 | DMA_IFCR_CTEIF2)
#define DEBUG_USART		USART2
#define DEBUG_IRQn		USART2_IRQn
#define DEBUG_IRQHandler	USART2_IRQHandler
#else
#define LINK_USART		USART2
#define LINK_TX_DMA		DMA1_Channel4
#define LINK_RX_DMA		DMA1_Channel5
#define LINK_TX_DMA_FLAGS	(DMA_IFCR_CTCIF4 | DMA_IFCR_CHTIF4 | DMA_IFCR_CTEIF4)
#define DEBUG_USART		USART1
#define DEBUG_IRQn		USART1_IRQn
#define DEBUG_IRQHandler	USART1_IRQHandler
#endif

#define USART_ERRORS		(USART_ISR_FE | USART_ISR_NE | USART_ISR_PE)

static uint8_t link_rx_buf[LINK_RX_SIZE];
static uint8_t link_tx_buf[LINK_TX_SIZE];
static size_t link_rx_tail;
static uint32_t link_rx_errors;

static uint8_t debug_buf[DEBUG_SIZE];
static volatile uint16_t debug_head;
static volatile uint16_t debug_tail;

// DEAT, DEDT and DEM are writable only while UE = 0 (RM0360 23.7.1, 23.7.3)
static void usart_config(USART_TypeDef *u, uint32_t baud, uint32_t cr1, uint32_t cr3)
{
	u->CR1 = 0;
	u->BRR = BRR(baud);
	u->CR3 = cr3;
	u->CR1 = cr1;
}

static void rs485_config(uint32_t baud, uint32_t cr1, uint32_t cr3)
{
	usart_config(USART1, baud, DE_TIME << USART_CR1_DEAT_Pos | DE_TIME << USART_CR1_DEDT_Pos | cr1,
		     USART_CR3_DEM | cr3);
}

static void rs485_pins(void)
{
	// RX pull-up: the transceiver output may float while DE is active
	board_pins_pull(GPIOA, PA10, PULL_UP);
	board_pins_af(GPIOA, PA9 | PA10 | PA12, 1);
}

// PA14 leaves SWCLK; SWD is unavailable while the firmware runs
static void ttl_pins(void)
{
	board_pins_pull(GPIOA, PA14, PULL_NONE);
	board_pins_pull(GPIOA, PA15, PULL_UP);
	board_pins_af(GPIOA, PA14 | PA15, 1);
}

// OVRDIS: an unread byte is overwritten instead of stopping reception with ORE; frames carry a CRC. DDRE = 0: a
// byte with a framing, noise or parity error is not transferred and DMA continues (RM0360 23.7.3).
void board_link_init(void)
{
	const uint32_t cr1 = USART_CR1_TE | USART_CR1_RE;
	const uint32_t cr3 = USART_CR3_OVRDIS | USART_CR3_DMAT | USART_CR3_DMAR;

	RCC->AHBENR |= RCC_AHBENR_DMA1EN;
	RCC->APB2ENR |= RCC_APB2ENR_USART1EN;
	RCC->APB1ENR |= RCC_APB1ENR_USART2EN;

	if (OPENRINSE_LINK_RS485)
		rs485_config(OPENRINSE_LINK_BAUD, cr1, cr3);
	else
		usart_config(USART2, OPENRINSE_LINK_BAUD, cr1, cr3);

	LINK_RX_DMA->CPAR = (uint32_t)&LINK_USART->RDR;
	LINK_RX_DMA->CMAR = (uint32_t)link_rx_buf;
	LINK_RX_DMA->CNDTR = LINK_RX_SIZE;
	LINK_RX_DMA->CCR = DMA_CCR_PL_1 | DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_EN;

	LINK_TX_DMA->CPAR = (uint32_t)&LINK_USART->TDR;
	LINK_TX_DMA->CCR = DMA_CCR_PL_1 | DMA_CCR_MINC | DMA_CCR_DIR;

	LINK_USART->CR1 |= USART_CR1_UE;

	if (OPENRINSE_LINK_RS485)
		rs485_pins();
	else
		ttl_pins();
}

size_t hw_link_read(uint8_t *buf, size_t max)
{
	uint32_t err = LINK_USART->ISR & USART_ERRORS;
	size_t head = LINK_RX_SIZE - LINK_RX_DMA->CNDTR;
	size_t n = 0;

	if (err) {
		LINK_USART->ICR = USART_ICR_FECF | USART_ICR_NCF | USART_ICR_PECF;
		link_rx_errors++;
	}

	if (head >= LINK_RX_SIZE)
		head = 0;
	while (link_rx_tail != head && n < max) {
		buf[n++] = link_rx_buf[link_rx_tail];
		link_rx_tail = (link_rx_tail + 1) % LINK_RX_SIZE;
	}
	return n;
}

bool hw_link_write(const uint8_t *buf, size_t len)
{
	if (LINK_TX_DMA->CNDTR != 0 || len > LINK_TX_SIZE)
		return false;
	if (len == 0)
		return true;

	memcpy(link_tx_buf, buf, len);
	LINK_TX_DMA->CCR &= ~DMA_CCR_EN;
	LINK_TX_DMA->CMAR = (uint32_t)link_tx_buf;
	LINK_TX_DMA->CNDTR = len;
	// Channel flags only, never CGIF (ES0219 2.3.1)
	DMA1->IFCR = LINK_TX_DMA_FLAGS;
	LINK_TX_DMA->CCR |= DMA_CCR_EN;
	return true;
}

uint32_t board_link_rx_errors(void)
{
	return link_rx_errors;
}

// Transmit only
void board_debug_init(void)
{
	const uint32_t cr1 = USART_CR1_TE | USART_CR1_UE;

	if (OPENRINSE_LINK_RS485) {
		usart_config(USART2, DEBUG_BAUD, cr1, 0);
		ttl_pins();
	} else {
		rs485_config(DEBUG_BAUD, cr1, 0);
		rs485_pins();
	}

	NVIC_SetPriority(DEBUG_IRQn, PRIO_DEBUG);
	NVIC_EnableIRQ(DEBUG_IRQn);
}

void DEBUG_IRQHandler(void)
{
	uint16_t tail = debug_tail;

	if (tail == debug_head) {
		DEBUG_USART->CR1 &= ~USART_CR1_TXEIE;
		return;
	}
	if (DEBUG_USART->ISR & USART_ISR_TXE) {
		DEBUG_USART->TDR = debug_buf[tail];
		debug_tail = (tail + 1) % DEBUG_SIZE;
	}
}

// Also called from the TIM6 interrupt (edgecap.c)
void hw_debug_write(const char *s, size_t len)
{
	uint32_t primask = __get_PRIMASK();
	uint16_t head;

	__disable_irq();
	head = debug_head;

	while (len--) {
		uint16_t next = (head + 1) % DEBUG_SIZE;

		if (next == debug_tail)
			break;
		debug_buf[head] = (uint8_t)*s++;
		head = next;
	}
	debug_head = head;
	DEBUG_USART->CR1 |= USART_CR1_TXEIE;
	__set_PRIMASK(primask);
}
