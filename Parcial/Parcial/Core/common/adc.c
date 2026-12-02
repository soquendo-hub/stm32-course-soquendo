/* Adquiere joystick X/Y usando TIM3 TRGO, ADC1 y DMA2 Stream0.
 * Autor: Steven Arley Oquendo Rave
 */
#include <stddef.h>
#include "stm32f4xx_hal.h"
#include "adc.h"
#include "system.h"

#define ADC_CHANNEL_COUNT       2U
#define ADC_DMA_WORDS           (ADC_CAPTURE_SAMPLES * ADC_CHANNEL_COUNT)
#define ADC_TIMER_CLOCK_HZ      100000000U
#define ADC_DEFAULT_RATE_KHZ    20U
#define ADC_MIN_RATE_KHZ        10U
#define ADC_MAX_RATE_KHZ        40U
#define ADC_POLL_TIMEOUT_MS     10U

static ADC_HandleTypeDef hadc1;
static DMA_HandleTypeDef hdma_adc1;
static TIM_HandleTypeDef htim3;
static uint16_t adc_dma_buf[ADC_DMA_WORDS];
static uint16_t adc_x[ADC_CAPTURE_SAMPLES];
static uint16_t adc_y[ADC_CAPTURE_SAMPLES];
static volatile bool adc_initialized = false;
static volatile bool adc_capture_busy = false;
static volatile bool adc_capture_data_ready = false;
static volatile bool adc_capture_done = false;
static volatile bool adc_csv_sending = false;
static uint32_t adc_rate_khz = ADC_DEFAULT_RATE_KHZ;

static bool adc_configure_scan(void);
static bool adc_configure_software_scan(void);
static bool adc_configure_tim3(uint32_t rate_khz);
static bool adc_configure_channel(uint32_t channel, uint32_t rank);

/*
 * Configura ADC1 a 12 bits, su secuencia X/Y y el TIM3 que genera los triggers.
 * El divisor ADC /4 mantiene el reloj de conversión en 25 MHz (APB2=100 MHz).
 */
bool adc_init(void)
{
	/* GPIO y DMA se preparan desde HAL_ADC_MspInit durante HAL_ADC_Init(). */
	hadc1.Instance = ADC1;
	hadc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV4;
	hadc1.Init.Resolution = ADC_RESOLUTION_12B;
	hadc1.Init.ScanConvMode = ENABLE;
	hadc1.Init.ContinuousConvMode = DISABLE;
	hadc1.Init.DiscontinuousConvMode = DISABLE;
	hadc1.Init.NbrOfDiscConversion = 0U;
	hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING;
	hadc1.Init.ExternalTrigConv = ADC_EXTERNALTRIGCONV_T3_TRGO;
	hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
	hadc1.Init.NbrOfConversion = ADC_CHANNEL_COUNT;
	hadc1.Init.DMAContinuousRequests = ENABLE;
	hadc1.Init.EOCSelection = ADC_EOC_SEQ_CONV;

	if (!adc_configure_scan() || !adc_configure_tim3(ADC_DEFAULT_RATE_KHZ)) {
		return false;
	}

	adc_rate_khz = ADC_DEFAULT_RATE_KHZ;
	adc_initialized = true;
	return true;
}

/* Inicia una captura finita de 512 pares X/Y (1024 halfwords intercalados). */
bool adc_start_capture(void)
{
	if (!adc_initialized || adc_capture_busy || adc_csv_sending) {
		return false;
	}

	adc_capture_done = false;
	adc_capture_data_ready = false;
	adc_capture_busy = true;
	if (HAL_ADC_Start_DMA(&hadc1, (uint32_t *)adc_dma_buf,
						  ADC_DMA_WORDS) != HAL_OK) {
		adc_capture_busy = false;
		return false;
	}
	return true;
}

/* Indica si el DMA está llenando el buffer de esta captura. */
bool adc_capture_is_busy(void)
{
	return adc_capture_busy;
}

/* El callback dejó el buffer DMA listo para que la FSM lo procese en main. */
bool adc_capture_data_pending(void)
{
	return adc_capture_data_ready;
}

/* Indica que los 512 pares ya se separaron y están listos para consulta/envío. */
bool adc_capture_is_done(void)
{
	return adc_capture_done;
}

/* Separa X/Y fuera de la interrupción y publica la captura para ADC SEND. */
bool adc_process_capture(void)
{
	if (!adc_capture_data_ready) {
		return false;
	}

	for (uint16_t index = 0U; index < ADC_CAPTURE_SAMPLES; index++) {
		adc_x[index] = adc_dma_buf[index * 2U];
		adc_y[index] = adc_dma_buf[(index * 2U) + 1U];
	}
	adc_capture_data_ready = false;
	adc_capture_done = true;
	return true;
}

/* Devuelve la frecuencia de disparo elegida, expresada en kHz. */
uint32_t adc_get_rate_khz(void)
{
	return adc_rate_khz;
}

/* Valida 10..40 kHz y ajusta ARR y el PWM de monitor en PC9. */
bool adc_set_rate_khz(uint32_t rate_khz)
{
	uint32_t period;

	if (!adc_initialized || adc_capture_busy ||
		(rate_khz < ADC_MIN_RATE_KHZ) || (rate_khz > ADC_MAX_RATE_KHZ)) {
		return false;
	}

	period = (ADC_TIMER_CLOCK_HZ / (rate_khz * 1000U)) - 1U;
	__HAL_TIM_SET_AUTORELOAD(&htim3, period);
	__HAL_TIM_SET_COMPARE(&htim3, TIM_CHANNEL_4, period / 2U);
	__HAL_TIM_SET_COUNTER(&htim3, 0U);
	adc_rate_khz = rate_khz;
	return true;
}

/* Copia un par de muestras ya capturadas sin exponer los buffers internos. */
bool adc_get_sample(uint16_t index, uint16_t *x_value, uint16_t *y_value)
{
	if (!adc_capture_done || (index >= ADC_CAPTURE_SAMPLES) ||
		(x_value == NULL) || (y_value == NULL)) {
		return false;
	}

	*x_value = adc_x[index];
	*y_value = adc_y[index];
	return true;
}

/*
 * Toma una lectura rápida X/Y para la vista joystick y el servo manual.
 * Reconfigura temporalmente el grupo regular a software y restaura después
 * la secuencia X/Y disparada por TIM3.
 */
bool adc_read_xy_once(uint16_t *x_value, uint16_t *y_value)
{
	bool conversion_ok = false;
	uint16_t sample_x = 0U;
	uint16_t sample_y = 0U;

	if (!adc_initialized || adc_capture_busy ||
		(x_value == NULL) || (y_value == NULL)) {
		return false;
	}

	if (adc_configure_software_scan() &&
		(HAL_ADC_Start(&hadc1) == HAL_OK) &&
		(HAL_ADC_PollForConversion(&hadc1, ADC_POLL_TIMEOUT_MS) == HAL_OK)) {
		sample_x = (uint16_t)HAL_ADC_GetValue(&hadc1);
		if (HAL_ADC_PollForConversion(&hadc1, ADC_POLL_TIMEOUT_MS) == HAL_OK) {
			sample_y = (uint16_t)HAL_ADC_GetValue(&hadc1);
			conversion_ok = true;
		}
	}
	(void)HAL_ADC_Stop(&hadc1);

	if (!adc_configure_scan()) {
		adc_initialized = false;
		return false;
	}
	if (conversion_ok) {
		*x_value = sample_x;
		*y_value = sample_y;
	}
	return conversion_ok;
}

/* Bloquea nuevas capturas mientras app_loop está transmitiendo el CSV. */
void adc_set_csv_sending(bool sending)
{
	adc_csv_sending = sending;
}

/* Informa si el arreglo está reservado para el envío CSV en curso. */
bool adc_is_csv_sending(void)
{
	return adc_csv_sending;
}

/* DMA2 Stream0 termina la captura; la FSM separa X/Y después, en main. */
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
	if (hadc->Instance == ADC1) {
		(void)HAL_ADC_Stop_DMA(hadc);
		adc_capture_busy = false;
		adc_capture_data_ready = true;
	}
}

/* Pasa la interrupción del flujo DMA a la HAL, que llama el callback completo. */
void DMA2_Stream0_IRQHandler(void)
{
	HAL_DMA_IRQHandler(&hdma_adc1);
}

/* HAL inicializa pines analógicos, ADC1 y el DMA asociado a sus datos. */
void HAL_ADC_MspInit(ADC_HandleTypeDef *hadc)
{
	GPIO_InitTypeDef gpio = {0};

	if (hadc->Instance != ADC1) {
		return;
	}

	__HAL_RCC_GPIOA_CLK_ENABLE();
	__HAL_RCC_ADC1_CLK_ENABLE();
	__HAL_RCC_DMA2_CLK_ENABLE();

	/* PA0=ADC1_IN0 (X) y PA1=ADC1_IN1 (Y), sin pulls digitales. */
	gpio.Pin = GPIO_PIN_0 | GPIO_PIN_1;
	gpio.Mode = GPIO_MODE_ANALOG;
	gpio.Pull = GPIO_NOPULL;
	HAL_GPIO_Init(GPIOA, &gpio);

	/* ADC1 usa DMA2 Stream0, canal 0, words de 16 bits en modo normal. */
	hdma_adc1.Instance = DMA2_Stream0;
	hdma_adc1.Init.Channel = DMA_CHANNEL_0;
	hdma_adc1.Init.Direction = DMA_PERIPH_TO_MEMORY;
	hdma_adc1.Init.PeriphInc = DMA_PINC_DISABLE;
	hdma_adc1.Init.MemInc = DMA_MINC_ENABLE;
	hdma_adc1.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
	hdma_adc1.Init.MemDataAlignment = DMA_MDATAALIGN_HALFWORD;
	hdma_adc1.Init.Mode = DMA_NORMAL;
	hdma_adc1.Init.Priority = DMA_PRIORITY_HIGH;
	hdma_adc1.Init.FIFOMode = DMA_FIFOMODE_DISABLE;
	if (HAL_DMA_Init(&hdma_adc1) != HAL_OK) {
		Error_Handler();
	}
	__HAL_LINKDMA(hadc, DMA_Handle, hdma_adc1);

	HAL_NVIC_SetPriority(DMA2_Stream0_IRQn, 2U, 0U);
	HAL_NVIC_EnableIRQ(DMA2_Stream0_IRQn);
}

/* Inicializa ADC1 y configura los dos rangos en el orden X seguido de Y. */
static bool adc_configure_scan(void)
{
	hadc1.Init.ScanConvMode = ENABLE;
	hadc1.Init.NbrOfConversion = ADC_CHANNEL_COUNT;
	hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING;
	hadc1.Init.ExternalTrigConv = ADC_EXTERNALTRIGCONV_T3_TRGO;
	hadc1.Init.EOCSelection = ADC_EOC_SEQ_CONV;
	if (HAL_ADC_Init(&hadc1) != HAL_OK) {
		return false;
	}

	if (!adc_configure_channel(ADC_CHANNEL_0, 1U)) {
		return false;
	}
	if (!adc_configure_channel(ADC_CHANNEL_1, 2U)) {
		return false;
	}
	return true;
}

/* Configura temporalmente una secuencia X/Y iniciada por software. */
static bool adc_configure_software_scan(void)
{
	hadc1.Init.ScanConvMode = ENABLE;
	hadc1.Init.NbrOfConversion = ADC_CHANNEL_COUNT;
	hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
	hadc1.Init.ExternalTrigConv = ADC_SOFTWARE_START;
	hadc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
	if (HAL_ADC_Init(&hadc1) != HAL_OK) {
		return false;
	}
	return adc_configure_channel(ADC_CHANNEL_0, 1U) &&
		   adc_configure_channel(ADC_CHANNEL_1, 2U);
}

/* Ajusta PSC=0 y ARR según el rate; TIM3_UPDATE se convierte en TRGO. */
static bool adc_configure_tim3(uint32_t rate_khz)
{
	GPIO_InitTypeDef gpio = {0};
	TIM_OC_InitTypeDef channel = {0};
	TIM_MasterConfigTypeDef master = {0};
	uint32_t period = (ADC_TIMER_CLOCK_HZ / (rate_khz * 1000U)) - 1U;

	__HAL_RCC_TIM3_CLK_ENABLE();
	htim3.Instance = TIM3;
	htim3.Init.Prescaler = 0U;
	htim3.Init.CounterMode = TIM_COUNTERMODE_UP;
	htim3.Init.Period = period;
	htim3.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
	htim3.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
	if (HAL_TIM_PWM_Init(&htim3) != HAL_OK) {
		return false;
	}

	channel.OCMode = TIM_OCMODE_PWM1;
	channel.Pulse = period / 2U;
	channel.OCPolarity = TIM_OCPOLARITY_HIGH;
	channel.OCFastMode = TIM_OCFAST_DISABLE;
	if (HAL_TIM_PWM_ConfigChannel(&htim3, &channel, TIM_CHANNEL_4) != HAL_OK) {
		return false;
	}

	master.MasterOutputTrigger = TIM_TRGO_UPDATE;
	master.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
	if (HAL_TIMEx_MasterConfigSynchronization(&htim3, &master) != HAL_OK) {
		return false;
	}

	/* PC9 es TIM3_CH4: señal opcional para medir el rate de muestreo. */
	__HAL_RCC_GPIOC_CLK_ENABLE();
	gpio.Pin = GPIO_PIN_9;
	gpio.Mode = GPIO_MODE_AF_PP;
	gpio.Pull = GPIO_NOPULL;
	gpio.Speed = GPIO_SPEED_FREQ_LOW;
	gpio.Alternate = GPIO_AF2_TIM3;
	HAL_GPIO_Init(GPIOC, &gpio);

	return HAL_TIM_PWM_Start(&htim3, TIM_CHANNEL_4) == HAL_OK;
}

/* Configura un canal del grupo regular con el mismo tiempo de muestreo. */
static bool adc_configure_channel(uint32_t channel_number, uint32_t rank)
{
	ADC_ChannelConfTypeDef channel = {0};

	channel.Channel = channel_number;
	channel.Rank = rank;
	channel.SamplingTime = ADC_SAMPLETIME_15CYCLES;
	return HAL_ADC_ConfigChannel(&hadc1, &channel) == HAL_OK;
}
