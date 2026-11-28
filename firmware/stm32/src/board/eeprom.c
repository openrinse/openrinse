#include "board.h"
#include "hw.h"

#define SCL			(1u << 8)	// PB8
#define SDA			(1u << 9)	// PB9

#define DEV_ADDR		(0x50u << 1)
#define EEPROM_SIZE		256u
#define PAGE_SIZE		16u
#define CALL_MS			20u
#define MAX_NBYTES		255u

// I2CCLK = HSI 8 MHz (RCC_CFGR3 I2C1SW reset value), 100 kHz timing from RM0360 table 75. 8 MHz meets the
// 4 MHz minimum for standard mode (ES0219 2.8.5); PCLK/I2CCLK = 6 is outside 1.5..3 (ES0219 2.8.10).
#define TIMINGR_100K_HSI	(1u << I2C_TIMINGR_PRESC_Pos | 4u << I2C_TIMINGR_SCLDEL_Pos | \
				 2u << I2C_TIMINGR_SDADEL_Pos | 0x0fu << I2C_TIMINGR_SCLH_Pos | \
				 0x13u << I2C_TIMINGR_SCLL_Pos)

#define HALF_BIT_US		5u

static uint32_t call_start;

static bool expired(void)
{
	return hw_millis() - call_start >= CALL_MS;
}

static void scl(bool high)
{
	if (high)
		GPIOB->BSRR = SCL;
	else
		GPIOB->BRR = SCL;
	board_delay_us(HALF_BIT_US);
}

// Clock out a slave that holds SDA low, then STOP (I2C-bus specification 3.1.16)
static void bus_recover(void)
{
	I2C1->CR1 &= ~I2C_CR1_PE;

	GPIOB->BSRR = SCL | SDA;
	board_pins_mode(GPIOB, SCL | SDA, PIN_OUTPUT);
	board_delay_us(HALF_BIT_US);
	for (unsigned i = 0; i < 9 && !(GPIOB->IDR & SDA); i++) {
		scl(false);
		scl(true);
	}
	scl(false);
	GPIOB->BRR = SDA;
	board_delay_us(HALF_BIT_US);
	scl(true);
	GPIOB->BSRR = SDA;
	board_delay_us(HALF_BIT_US);

	board_pins_af(GPIOB, SCL | SDA, 1);
	I2C1->CR1 |= I2C_CR1_PE;
}

void board_eeprom_init(void)
{
	RCC->APB1ENR |= RCC_APB1ENR_I2C1EN;

	GPIOB->OTYPER |= SCL | SDA;
	board_pins_pull(GPIOB, SCL | SDA, PULL_UP);

	I2C1->CR1 = 0;
	I2C1->TIMINGR = TIMINGR_100K_HSI;
	bus_recover();
}

static bool wait_isr(uint32_t flag)
{
	for (;;) {
		uint32_t isr = I2C1->ISR;

		if (isr & flag)
			return true;
		// Spurious in master mode, transfer continues (ES0219 2.8.6)
		if (isr & I2C_ISR_BERR)
			I2C1->ICR = I2C_ICR_BERRCF;
		if ((isr & (I2C_ISR_NACKF | I2C_ISR_ARLO)) || expired())
			return false;
	}
}

// STOP follows AUTOEND or a NACK (RM0360 22.4.10); without it the bus is stuck and is recovered
static bool finish(bool ok)
{
	while (!(I2C1->ISR & I2C_ISR_STOPF)) {
		if (expired()) {
			bus_recover();
			return false;
		}
	}
	if (I2C1->ISR & (I2C_ISR_NACKF | I2C_ISR_ARLO))
		ok = false;
	I2C1->ICR = I2C_ICR_STOPCF | I2C_ICR_NACKCF | I2C_ICR_ARLOCF | I2C_ICR_BERRCF;
	return ok;
}

static bool bus_ready(void)
{
	if (I2C1->ISR & I2C_ISR_BUSY)
		bus_recover();
	return !(I2C1->ISR & I2C_ISR_BUSY);
}

static uint32_t cr2(size_t nbytes)
{
	return DEV_ADDR | (uint32_t)nbytes << I2C_CR2_NBYTES_Pos | I2C_CR2_START;
}

static bool read_chunk(uint8_t addr, uint8_t *buf, size_t len)
{
	I2C1->CR2 = cr2(1);
	if (!wait_isr(I2C_ISR_TXIS))
		return finish(false);
	I2C1->TXDR = addr;
	if (!wait_isr(I2C_ISR_TC))
		return finish(false);

	I2C1->CR2 = cr2(len) | I2C_CR2_RD_WRN | I2C_CR2_AUTOEND;
	for (size_t i = 0; i < len; i++) {
		if (!wait_isr(I2C_ISR_RXNE))
			return finish(false);
		buf[i] = (uint8_t)I2C1->RXDR;
	}
	return finish(true);
}

static bool write_page(uint8_t addr, const uint8_t *buf, size_t len)
{
	I2C1->CR2 = cr2(1 + len) | I2C_CR2_AUTOEND;
	if (!wait_isr(I2C_ISR_TXIS))
		return finish(false);
	I2C1->TXDR = addr;
	for (size_t i = 0; i < len; i++) {
		if (!wait_isr(I2C_ISR_TXIS))
			return finish(false);
		I2C1->TXDR = buf[i];
	}
	return finish(true);
}

// The device does not acknowledge its address during the internal write cycle
static bool write_cycle_done(void)
{
	do {
		I2C1->CR2 = cr2(0) | I2C_CR2_AUTOEND;
		if (finish(true))
			return true;
	} while (!expired());
	return false;
}

bool hw_eeprom_read(uint8_t addr, uint8_t *buf, size_t len)
{
	call_start = hw_millis();
	if (addr + len > EEPROM_SIZE)
		return false;
	if (!bus_ready())
		return false;

	while (len) {
		size_t n = len < MAX_NBYTES ? len : MAX_NBYTES;

		if (!read_chunk(addr, buf, n))
			return false;
		addr += n;
		buf += n;
		len -= n;
	}
	return true;
}

bool hw_eeprom_write(uint8_t addr, const uint8_t *buf, size_t len)
{
	call_start = hw_millis();
	if (addr + len > EEPROM_SIZE)
		return false;
	if (!bus_ready())
		return false;

	while (len) {
		size_t n = PAGE_SIZE - addr % PAGE_SIZE;

		if (n > len)
			n = len;
		if (!write_page(addr, buf, n) || !write_cycle_done())
			return false;
		addr += n;
		buf += n;
		len -= n;
	}
	return true;
}
