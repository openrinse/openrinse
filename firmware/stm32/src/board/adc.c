#include "board.h"
#include "hw.h"

#define PA4			(1u << 4)

#define SETS			16u		// conversion sets averaged per reading

// VREFINT raw value at VDDA = 3.3 V, 30 degC (DS9773 table 4)
#define VREFINT_CAL		(*(const uint16_t *)0x1FFFF7BAu)
#define VDDA_CHARAC_MV		3300u
#define NUM_CODES		4096u

// 239.5 ADC cycles = 17 us at 14 MHz; VREFINT needs >= 4 us (DS9773 table 24)
#define SMP_239_5		7u

#define WAIT_MS			2

// Upward scan: IN4 (NTC), IN17 (VREFINT) per set
static volatile uint16_t samples[2 * SETS];
static uint16_t last_mv;

static void dma_start(void)
{
	DMA1_Channel1->CCR &= ~DMA_CCR_EN;
	DMA1_Channel1->CPAR = (uint32_t)&ADC1->DR;
	DMA1_Channel1->CMAR = (uint32_t)samples;
	DMA1_Channel1->CNDTR = 2 * SETS;
	DMA1_Channel1->CCR = DMA_CCR_MSIZE_0 | DMA_CCR_PSIZE_0 | DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_EN;
}

void board_adc_init(void)
{
	RCC->APB2ENR |= RCC_APB2ENR_ADCEN;
	RCC->AHBENR |= RCC_AHBENR_DMA1EN;
	RCC->CR2 |= RCC_CR2_HSI14ON;
	board_wait_ms(&RCC->CR2, RCC_CR2_HSI14RDY, RCC_CR2_HSI14RDY, WAIT_MS);

	board_pins_mode(GPIOA, PA4, PIN_ANALOG);

	// Single calibration: repeated calibrations can leave ADCAL set (ES0219 2.4.1)
	ADC1->CFGR2 = 0;
	ADC1->CR = ADC_CR_ADCAL;
	board_wait_ms(&ADC1->CR, ADC_CR_ADCAL, 0, WAIT_MS);

	// DMAEN only after calibration (RM0360 12.5.5)
	ADC1->CFGR1 = ADC_CFGR1_CONT | ADC_CFGR1_OVRMOD | ADC_CFGR1_DMACFG | ADC_CFGR1_DMAEN;
	ADC1->SMPR = SMP_239_5;
	ADC1->CHSELR = ADC_CHSELR_CHSEL4 | ADC_CHSELR_CHSEL17;
	ADC1_COMMON->CCR = ADC_CCR_VREFEN;

	// ADEN set within 4 ADC clocks after calibration is reset again: repeat until ADRDY (ES0219 2.4.3)
	ADC1->ISR = ADC_ISR_ADRDY;
	uint32_t start = hw_millis();
	while (!(ADC1->ISR & ADC_ISR_ADRDY) && hw_millis() - start <= WAIT_MS)
		ADC1->CR |= ADC_CR_ADEN;

	dma_start();
	ADC1->CR |= ADC_CR_ADSTART;
}

// OVR stops DMA requests until cleared (RM0360 12.5.5); restart so that the IN4/IN17 order stays aligned
static void adc_restart(void)
{
	ADC1->CR |= ADC_CR_ADSTP;
	board_wait_ms(&ADC1->CR, ADC_CR_ADSTART, 0, WAIT_MS);
	ADC1->ISR = ADC_ISR_OVR;
	dma_start();
	ADC1->CR |= ADC_CR_ADSTART;
}

// V = VDDA_Charac * VREFINT_CAL * ADC_DATA / (VREFINT_DATA * NUM_CODES) (RM0360 12.8)
uint16_t board_adc_ntc_mv(void)
{
	uint32_t ntc = 0, vref = 0;
	uint64_t mv;

	if (ADC1->ISR & ADC_ISR_OVR) {
		adc_restart();
		return last_mv;
	}
	if (!(DMA1->ISR & DMA_ISR_TCIF1))
		return 0;

	for (unsigned i = 0; i < SETS; i++) {
		ntc += samples[2 * i];
		vref += samples[2 * i + 1];
	}
	if (vref == 0)
		return 0;

	mv = (uint64_t)VDDA_CHARAC_MV * VREFINT_CAL * ntc / ((uint64_t)vref * NUM_CODES);
	last_mv = mv > UINT16_MAX ? UINT16_MAX : (uint16_t)mv;
	return last_mv;
}
