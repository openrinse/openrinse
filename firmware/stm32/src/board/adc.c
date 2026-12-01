#include "board.h"
#include "hw.h"

#define PA4			(1u << 4)

#define SAMPLES			16u		// conversions averaged per reading
#define STALE_MS		50u		// no complete transfer for this long: 0 mV (NTC fault); one takes 0.3 ms

// The NTC divider and VDDA share the 3.3 V rail: the reading is a ratio, scaled to the nominal rail
#define RAIL_MV			3300u
#define NUM_CODES		4096u

// 239.5 ADC cycles = 17 us at 14 MHz
#define SMP_239_5		7u

#define WAIT_MS			2

static volatile uint16_t samples[SAMPLES];
static uint16_t last_mv;
static uint32_t fresh_ms;

static void dma_start(void)
{
	DMA1_Channel1->CCR &= ~DMA_CCR_EN;
	DMA1_Channel1->CPAR = (uint32_t)&ADC1->DR;
	DMA1_Channel1->CMAR = (uint32_t)samples;
	DMA1_Channel1->CNDTR = SAMPLES;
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
	ADC1->CHSELR = ADC_CHSELR_CHSEL4;

	// ADEN set within 4 ADC clocks after calibration is reset again: repeat until ADRDY (ES0219 2.4.3)
	ADC1->ISR = ADC_ISR_ADRDY;
	uint32_t start = hw_millis();
	while (!(ADC1->ISR & ADC_ISR_ADRDY) && hw_millis() - start <= WAIT_MS)
		ADC1->CR |= ADC_CR_ADEN;

	dma_start();
	ADC1->CR |= ADC_CR_ADSTART;
}

// OVR stops DMA requests until cleared (RM0360 12.5.5)
static void adc_restart(void)
{
	ADC1->CR |= ADC_CR_ADSTP;
	board_wait_ms(&ADC1->CR, ADC_CR_ADSTART, 0, WAIT_MS);
	ADC1->ISR = ADC_ISR_OVR;
	dma_start();
	ADC1->CR |= ADC_CR_ADSTART;
}

uint16_t board_adc_ntc_mv(void)
{
	uint32_t sum = 0;

	if (ADC1->ISR & ADC_ISR_OVR) {
		adc_restart();
		return last_mv;
	}
	if (!(DMA1->ISR & DMA_ISR_TCIF1)) {
		if (hw_millis() - fresh_ms > STALE_MS)
			last_mv = 0;
		return last_mv;
	}
	DMA1->IFCR = DMA_IFCR_CTCIF1;
	fresh_ms = hw_millis();
	for (unsigned i = 0; i < SAMPLES; i++)
		sum += samples[i];
	last_mv = (uint16_t)(sum * RAIL_MV / (SAMPLES * NUM_CODES));
	return last_mv;
}
