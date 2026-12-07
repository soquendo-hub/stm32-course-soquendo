/* Adquiere 2 canales analógicos (PA0=X, PA1=Y) a 12 bits usando TIM3 TRGO (hardware), ADC1 y DMA2 Stream0.
 * Autor: Steven Arley Oquendo Rave
 */
#include <stddef.h>                    /* Define NULL para validar punteros de salida */
#include "stm32f4xx_hal.h"             /* Cabecera principal de HAL (ADC, DMA, TIM, GPIO, NVIC) */
#include "adc.h"                       /* Constante ADC_CAPTURE_SAMPLES (512) y prototipos públicos */
#include "system.h"                    /* Prototipo de Error_Handler() si falla DMA2 */

#define ADC_CHANNEL_COUNT       2U                                     /* Dos canales escaneados por cada trigger: IN0 (X) e IN1 (Y) */
#define ADC_DMA_WORDS           (ADC_CAPTURE_SAMPLES * ADC_CHANNEL_COUNT) /* 512 pares x 2 canales = 1024 halfwords (uint16_t) */
#define ADC_TIMER_CLOCK_HZ      100000000U                             /* TIM3 está en APB1 (PCLK1=50 MHz, /2) -> reloj timer = 100 MHz */
#define ADC_DEFAULT_RATE_KHZ    20U                                    /* Frecuencia de muestreo inicial: 20 kHz (cumple Nyquist para 3 kHz) */
#define ADC_MIN_RATE_KHZ        10U                                    /* Mínimo configurable por UART: 10 kHz (> 3x señal máx de 3 kHz) */
#define ADC_MAX_RATE_KHZ        40U                                    /* Máximo configurable por UART: 40 kHz */
#define ADC_LIVE_TIMEOUT_MS     10U                                    /* Tiempo máximo de espera al tomar 1 par X/Y puntual */

static ADC_HandleTypeDef hadc1;                                        /* Handle HAL de ADC1 (static porque HAL y DMA lo referencian) */
static DMA_HandleTypeDef hdma_adc1;                                    /* Handle HAL de DMA2_Stream0 Canal 0 (ADC1 -> RAM) */
static TIM_HandleTypeDef htim3;                                        /* Handle HAL de TIM3 (genera TRGO por hardware y PWM monitor en PC9) */
static uint16_t adc_dma_buf[ADC_DMA_WORDS];                            /* Buffer intercalado donde escribe DMA: [X0, Y0, X1, Y1, ..., X511, Y511] */
static uint16_t adc_live_dma_buf[ADC_CHANNEL_COUNT];                   /* Buffer corto de 2 halfwords [X, Y] para lecturas puntuales cada 50 ms */
static uint16_t adc_x[ADC_CAPTURE_SAMPLES];                            /* Arreglo final de 512 muestras de 12 bits del canal X (PA0) */
static uint16_t adc_y[ADC_CAPTURE_SAMPLES];                            /* Arreglo final de 512 muestras de 12 bits del canal Y (PA1) */
static volatile bool adc_initialized = false;                          /* true cuando ADC1, DMA2 y TIM3 terminaron de configurarse */
static volatile bool adc_capture_busy = false;                         /* true mientras DMA2 llena los 1024 halfwords de ADC CAPTURE */
static volatile bool adc_capture_data_ready = false;                   /* Bandera levantada por la ISR al completar DMA; la consume la FSM */
static volatile bool adc_capture_done = false;                         /* true cuando adc_x[] y adc_y[] ya fueron separados y están listos */
static volatile bool adc_live_read_active = false;                     /* Distingue en el callback si el DMA correspondía a una lectura puntual */
static volatile bool adc_live_read_done = false;                       /* Se vuelve true al finalizar el par X/Y puntual */
static volatile bool adc_csv_sending = false;                          /* true mientras app_loop() envía el CSV; impide sobreescribir adc_x/adc_y */
static uint32_t adc_rate_khz = ADC_DEFAULT_RATE_KHZ;                   /* Frecuencia de muestreo vigente en kHz (10..40) */

/* Prototipos privados de configuración del escaneo ADC1, temporizador TIM3 y canales regulares */
static bool adc_configure_scan(void);
static bool adc_configure_tim3(uint32_t rate_khz);
static bool adc_configure_channel(uint32_t channel, uint32_t rank);

/*
 * Configura ADC1 a 12 bits en modo Scan (2 canales) disparado externamente por TIM3_TRGO
 * (bits EXTEN y EXTSEL en ADC_CR2, sin usar interrupción del timer) y arranca TIM3 a 20 kHz.
 * El prescaler ADC /4 divide APB2 (100 MHz) -> ADCCLK = 25 MHz (dentro del límite de 36 MHz).
 */
bool adc_init(void)
{
	/* GPIO (PA0/PA1) y DMA2_Stream0 se configuran en HAL_ADC_MspInit() cuando llama HAL_ADC_Init(). */
	hadc1.Instance = ADC1;                                             /* Selecciona el periférico físico ADC1 */
	hadc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV4;              /* ADCCLK = PCLK2 / 4 = 100 MHz / 4 = 25 MHz (máx permitido 36 MHz) */
	hadc1.Init.Resolution = ADC_RESOLUTION_12B;                        /* Resolución de 12 bits (rango 0..4095, exigido por la rúbrica) */
	hadc1.Init.ScanConvMode = ENABLE;                                  /* Modo Scan: convierte toda la secuencia (Rank 1=PA0, Rank 2=PA1) por trigger */
	hadc1.Init.ContinuousConvMode = DISABLE;                           /* Sin modo continuo: cada conversión espera al siguiente pulso TIM3_TRGO */
	hadc1.Init.DiscontinuousConvMode = DISABLE;                        /* Convierte ambos canales en cada trigger sin dividir en subgrupos */
	hadc1.Init.NbrOfDiscConversion = 0U;                               /* No aplica al estar deshabilitado el modo discontinuo */
	hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING; /* Configura EXTEN en ADC_CR2: disparo por flanco de subida externo */
	hadc1.Init.ExternalTrigConv = ADC_EXTERNALTRIGCONV_T3_TRGO;        /* Configura EXTSEL en ADC_CR2: fuente = evento TRGO de TIM3 */
	hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;                        /* Alineación a la derecha: bits 11..0 contienen el valor 0..4095 */
	hadc1.Init.NbrOfConversion = ADC_CHANNEL_COUNT;                    /* Longitud de la secuencia regular = 2 canales (L = 1 en ADC_SQR1) */
	hadc1.Init.DMAContinuousRequests = ENABLE;                         /* Bit DDS=1 en ADC_CR2: sigue generando peticiones DMA tras cada conversión */
	hadc1.Init.EOCSelection = ADC_EOC_SEQ_CONV;                        /* Bandera EOC al final de la secuencia (DMA igualmente transfiere cada canal) */

	if (!adc_configure_scan() || !adc_configure_tim3(ADC_DEFAULT_RATE_KHZ)) {
		return false;
	}

	adc_rate_khz = ADC_DEFAULT_RATE_KHZ;                               /* Registra la tasa inicial (20 kHz) */
	adc_initialized = true;                                            /* Habilita el uso del resto de funciones del módulo */
	return true;
}

/* Arma DMA2_Stream0 para capturar 512 pares X/Y (1024 halfwords) sin intervención de la CPU. */
bool adc_start_capture(void)
{
	/* Impide iniciar si no está inicializado o si hay captura, lectura puntual o envío CSV en curso */
	if (!adc_initialized || adc_capture_busy || adc_live_read_active ||
		adc_csv_sending) {
		return false;
	}

	adc_capture_done = false;                                          /* Invalida la captura anterior hasta terminar la nueva */
	adc_capture_data_ready = false;                                    /* Limpia la bandera pendiente antes de armar DMA */
	adc_capture_busy = true;                                           /* Marca el ADC ocupado durante los 512 triggers de TIM3 */
	/* Arranca ADC1 + DMA2_Stream0 para 1024 transferencias de 16 bits; al terminar saltará DMA2_Stream0_IRQHandler */
	if (HAL_ADC_Start_DMA(&hadc1, (uint32_t *)adc_dma_buf,
						  ADC_DMA_WORDS) != HAL_OK) {
		adc_capture_busy = false;
		return false;
	}
	return true;
}

/* Informa si DMA2 está actualmente capturando las 512 parejas. */
bool adc_capture_is_busy(void)
{
	return adc_capture_busy;
}

/* Informa a la FSM que el DMA ya terminó y adc_dma_buf[] espera separación de canales. */
bool adc_capture_data_pending(void)
{
	return adc_capture_data_ready;
}

/* Informa si los arreglos adc_x[512] y adc_y[512] ya contienen una captura válida lista para ADC SEND. */
bool adc_capture_is_done(void)
{
	return adc_capture_done;
}

/*
 * Separa el buffer intercalado del DMA ([X0,Y0,X1,Y1,...]) en los dos arreglos independientes
 * adc_x[512] y adc_y[512]. Se ejecuta en contexto normal (estado APP_STATE_ADC_PROCESS de la FSM),
 * nunca dentro de la interrupción de DMA, para mantener la ISR lo más corta posible.
 */
bool adc_process_capture(void)
{
	if (!adc_capture_data_ready) {                                     /* Solo procesa si hay datos nuevos entregados por DMA */
		return false;
	}

	for (uint16_t index = 0U; index < ADC_CAPTURE_SAMPLES; index++) {
		adc_x[index] = adc_dma_buf[index * 2U];                        /* Posiciones pares (0, 2, 4, ...) = Rank 1 = PA0 (eje X) */
		adc_y[index] = adc_dma_buf[(index * 2U) + 1U];                 /* Posiciones impares (1, 3, 5, ...) = Rank 2 = PA1 (eje Y) */
	}
	adc_capture_data_ready = false;                                    /* Consume la bandera de datos pendientes */
	adc_capture_done = true;                                           /* Publica que adc_x[] y adc_y[] están listos para ADC SEND */
	return true;
}

/* Devuelve la frecuencia de muestreo vigente en kHz (para ADC STATUS). */
uint32_t adc_get_rate_khz(void)
{
	return adc_rate_khz;
}

/*
 * Reconfigura la frecuencia de muestreo de TIM3 (10..40 kHz) cambiando ARR:
 *   ARR = (100 MHz / (rate_khz * 1000)) - 1
 * Ejemplos: 20 kHz -> ARR = 4999; 10 kHz -> ARR = 9999; 40 kHz -> ARR = 2499.
 * También actualiza CCR4 = ARR / 2 para mantener 50 % de duty en la señal de verificación PC9.
 */
bool adc_set_rate_khz(uint32_t rate_khz)
{
	uint32_t period;                                                   /* Nuevo valor de ARR para TIM3 */

	/* Rechaza cambios durante una captura activa o fuera del rango permitido [10, 40] kHz */
	if (!adc_initialized || adc_capture_busy ||
		(rate_khz < ADC_MIN_RATE_KHZ) || (rate_khz > ADC_MAX_RATE_KHZ)) {
		return false;
	}

	period = (ADC_TIMER_CLOCK_HZ / (rate_khz * 1000U)) - 1U;           /* Con PSC = 0, cada tick dura 10 ns (100 MHz) */
	__HAL_TIM_SET_AUTORELOAD(&htim3, period);                          /* Fija el nuevo periodo de TIM3 (frecuencia de TRGO) */
	__HAL_TIM_SET_COMPARE(&htim3, TIM_CHANNEL_4, period / 2U);         /* Ajusta CCR4 al 50 % para medir la frecuencia real en PC9 */
	__HAL_TIM_SET_COUNTER(&htim3, 0U);                                 /* Reinicia CNT a 0 para aplicar la nueva tasa sin desbordar */
	adc_rate_khz = rate_khz;                                           /* Guarda la nueva frecuencia para ADC STATUS */
	return true;
}

/* Entrega una pareja (X, Y) de la captura almacenada sin exponer los arreglos estáticos internos. */
bool adc_get_sample(uint16_t index, uint16_t *x_value, uint16_t *y_value)
{
	if (!adc_capture_done || (index >= ADC_CAPTURE_SAMPLES) ||
		(x_value == NULL) || (y_value == NULL)) {
		return false;
	}

	*x_value = adc_x[index];                                           /* Muestra index del canal X (PA0) */
	*y_value = adc_y[index];                                           /* Muestra index del canal Y (PA1) */
	return true;
}

/*
 * Toma una sola pareja [X, Y] en vivo (2 halfwords por DMA2) usando el mismo disparo TIM3_TRGO.
 * Se invoca cada 50 ms desde joystick_sample_update() solo cuando NO hay captura de 512 muestras;
 * a 20 kHz tarda apenas ~50 us en completarse.
 */
bool adc_read_xy_once(uint16_t *x_value, uint16_t *y_value)
{
	uint32_t start_ms;                                                 /* Marca de tiempo para timeout de seguridad */

	/* Nunca interfiere con una captura de 512 muestras en curso */
	if (!adc_initialized || adc_capture_busy ||
		(x_value == NULL) || (y_value == NULL)) {
		return false;
	}

	adc_live_read_done = false;                                        /* Se pondrá true en HAL_ADC_ConvCpltCallback() */
	adc_live_read_active = true;                                       /* Indica al callback que esta transferencia es puntual (2 datos) */
	if (HAL_ADC_Start_DMA(&hadc1, (uint32_t *)adc_live_dma_buf,
						  ADC_CHANNEL_COUNT) != HAL_OK) {
		adc_live_read_active = false;
		return false;
	}

	/* Espera breve (máx 10 ms; típicamente < 0,1 ms) a que ocurra el próximo flanco TIM3_TRGO */
	start_ms = HAL_GetTick();
	while (!adc_live_read_done &&
		   ((HAL_GetTick() - start_ms) < ADC_LIVE_TIMEOUT_MS)) {
		/* Bucle corto mientras DMA2 transfiere los 2 halfwords */
	}
	if (!adc_live_read_done) {                                         /* Si expiró el timeout, detiene DMA limpiamente */
		adc_live_read_active = false;
		(void)HAL_ADC_Stop_DMA(&hadc1);
		return false;
	}

	*x_value = adc_live_dma_buf[0];                                    /* Rank 1: lectura actual de PA0 (eje X) */
	*y_value = adc_live_dma_buf[1];                                    /* Rank 2: lectura actual de PA1 (eje Y) */
	return true;
}

/* Marca o libera el bloqueo que impide iniciar ADC CAPTURE mientras se transmite el CSV. */
void adc_set_csv_sending(bool sending)
{
	adc_csv_sending = sending;
}

/* Indica si actualmente se están enviando las 512 filas CSV por UART. */
bool adc_is_csv_sending(void)
{
	return adc_csv_sending;
}

/*
 * Callback invocado por HAL (desde DMA2_Stream0_IRQHandler) al completarse la transferencia DMA:
 * detiene el DMA de ADC1 y solo levanta banderas (cero bucles pesados en la interrupción).
 */
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
	if (hadc->Instance == ADC1) {
		(void)HAL_ADC_Stop_DMA(hadc);                                  /* Detiene ADC1/DMA al completar el conteo exacto */
		if (adc_live_read_active) {                                    /* Caso 1: era la lectura puntual de 2 muestras (joystick) */
			adc_live_read_active = false;
			adc_live_read_done = true;                                 /* Desbloquea adc_read_xy_once() */
		} else {                                                       /* Caso 2: era la captura de 512 pares (1024 halfwords) */
			adc_capture_busy = false;                                  /* Libera el hardware ADC */
			adc_capture_data_ready = true;                             /* Avisa a la FSM para pasar a APP_STATE_ADC_PROCESS */
		}
	}
}

/* Vector de interrupción de DMA2_Stream0: atiende el fin de transferencia de ADC1 hacia RAM. */
void DMA2_Stream0_IRQHandler(void)
{
	HAL_DMA_IRQHandler(&hdma_adc1);                                    /* Limpia banderas de DMA2 e invoca HAL_ADC_ConvCpltCallback() */
}

/* Hook llamado automáticamente por HAL_ADC_Init() para configurar GPIO analógicos, DMA2_Stream0 y NVIC. */
void HAL_ADC_MspInit(ADC_HandleTypeDef *hadc)
{
	GPIO_InitTypeDef gpio = {0};

	if (hadc->Instance != ADC1) {
		return;
	}

	/* 1. Encender relojes de GPIOA (PA0/PA1), ADC1 (APB2) y DMA2 (AHB1) */
	__HAL_RCC_GPIOA_CLK_ENABLE();
	__HAL_RCC_ADC1_CLK_ENABLE();
	__HAL_RCC_DMA2_CLK_ENABLE();

	/* 2. PA0 = ADC1_IN0 (X) y PA1 = ADC1_IN1 (Y) en modo analógico estricto sin pull-up/down (no cargar el potenciómetro) */
	gpio.Pin = GPIO_PIN_0 | GPIO_PIN_1;
	gpio.Mode = GPIO_MODE_ANALOG;                                      /* Desconecta el buffer digital Schmitt para lectura analógica pura */
	gpio.Pull = GPIO_NOPULL;                                           /* Sin pull interno */
	HAL_GPIO_Init(GPIOA, &gpio);

	/* 3. Configurar DMA2_Stream0 Canal 0: transfiere palabras de 16 bits (halfword) desde ADC1->DR hacia RAM */
	hdma_adc1.Instance = DMA2_Stream0;                                 /* Stream fijo de DMA2 para ADC1 según tabla de mapeo del RM0383 */
	hdma_adc1.Init.Channel = DMA_CHANNEL_0;                            /* Canal 0 selecciona ADC1 en DMA2_Stream0 */
	hdma_adc1.Init.Direction = DMA_PERIPH_TO_MEMORY;                   /* Dirección: ADC1->DR -> arreglo uint16_t en RAM */
	hdma_adc1.Init.PeriphInc = DMA_PINC_DISABLE;                       /* Siempre lee del mismo registro fijo ADC1->DR */
	hdma_adc1.Init.MemInc = DMA_MINC_ENABLE;                           /* Avanza por cada elemento uint16_t del buffer destino */
	hdma_adc1.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;      /* Lee 16 bits (contiene los 12 bits de ADC1->DR) */
	hdma_adc1.Init.MemDataAlignment = DMA_MDATAALIGN_HALFWORD;         /* Escribe 16 bits (uint16_t) en memoria */
	hdma_adc1.Init.Mode = DMA_NORMAL;                                  /* Captura finita: se detiene automáticamente al llegar a 1024 (o 2) */
	hdma_adc1.Init.Priority = DMA_PRIORITY_HIGH;                       /* Prioridad alta para evitar overrun del ADC a 40 kHz */
	hdma_adc1.Init.FIFOMode = DMA_FIFOMODE_DISABLE;                    /* Modo directo sin FIFO interno */
	if (HAL_DMA_Init(&hdma_adc1) != HAL_OK) {
		Error_Handler();
	}
	__HAL_LINKDMA(hadc, DMA_Handle, hdma_adc1);                        /* Enlaza bidireccionalmente hadc1 con hdma_adc1 */

	/* 4. Habilitar IRQ de DMA2_Stream0 con prioridad 2 (mismo nivel que UART/DMA, sobre TIM2=3 e I2C=4) */
	HAL_NVIC_SetPriority(DMA2_Stream0_IRQn, 2U, 0U);
	HAL_NVIC_EnableIRQ(DMA2_Stream0_IRQn);
}

/* Aplica la configuración de escaneo en ADC1 y define el orden de la secuencia: Rank 1 = IN0 (X), Rank 2 = IN1 (Y). */
static bool adc_configure_scan(void)
{
	hadc1.Init.ScanConvMode = ENABLE;
	hadc1.Init.NbrOfConversion = ADC_CHANNEL_COUNT;
	hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING; /* Bits EXTEN = 01 en ADC_CR2 */
	hadc1.Init.ExternalTrigConv = ADC_EXTERNALTRIGCONV_T3_TRGO;        /* Bits EXTSEL = 1000 en ADC_CR2 (TIM3_TRGO) */
	hadc1.Init.EOCSelection = ADC_EOC_SEQ_CONV;
	hadc1.Init.DMAContinuousRequests = ENABLE;
	if (HAL_ADC_Init(&hadc1) != HAL_OK) {                              /* Llama HAL_ADC_MspInit() y escribe CR1, CR2 y SQR1 */
		return false;
	}

	if (!adc_configure_channel(ADC_CHANNEL_0, 1U)) {                   /* Rank 1 (ADC_SQR3 SQ1) -> PA0 (eje X / señal 1) */
		return false;
	}
	if (!adc_configure_channel(ADC_CHANNEL_1, 2U)) {                   /* Rank 2 (ADC_SQR3 SQ2) -> PA1 (eje Y / señal 2) */
		return false;
	}
	return true;
}

/*
 * Configura TIM3 como reloj maestro del muestreo (sin habilitar ninguna interrupción de TIM3):
 * - Reloj TIM3 = 100 MHz (APB1 x 2), PSC = 0 -> resolución de 10 ns por tick.
 * - En cada evento de actualización (UPDATE) emite el pulso hardware TRGO que dispara a ADC1.
 * - Además saca PWM al 50 % por TIM3_CH4 (PC9) para poder medir la frecuencia de muestreo en osciloscopio.
 */
static bool adc_configure_tim3(uint32_t rate_khz)
{
	GPIO_InitTypeDef gpio = {0};
	TIM_OC_InitTypeDef channel = {0};
	TIM_MasterConfigTypeDef master = {0};
	uint32_t period = (ADC_TIMER_CLOCK_HZ / (rate_khz * 1000U)) - 1U;  /* Para 20 kHz: (100 MHz / 20 kHz) - 1 = 4999 */

	__HAL_RCC_TIM3_CLK_ENABLE();                                       /* Enciende el reloj de TIM3 en APB1 */
	htim3.Instance = TIM3;
	htim3.Init.Prescaler = 0U;                                         /* Sin prescaler: cuenta a 100 MHz completos */
	htim3.Init.CounterMode = TIM_COUNTERMODE_UP;                       /* Conteo ascendente 0..ARR */
	htim3.Init.Period = period;                                        /* Fija el periodo de disparo (1 / rate_khz) */
	htim3.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
	htim3.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;      /* Registro sombra en ARR para cambios seguros de rate */
	if (HAL_TIM_PWM_Init(&htim3) != HAL_OK) {
		return false;
	}

	/* Canal 4 en PWM al 50 % de duty solo como señal de verificación visual en osciloscopio (PC9) */
	channel.OCMode = TIM_OCMODE_PWM1;
	channel.Pulse = period / 2U;                                       /* Duty cycle = 50 % */
	channel.OCPolarity = TIM_OCPOLARITY_HIGH;
	channel.OCFastMode = TIM_OCFAST_DISABLE;
	if (HAL_TIM_PWM_ConfigChannel(&htim3, &channel, TIM_CHANNEL_4) != HAL_OK) {
		return false;
	}

	/* Conecta el evento UPDATE de TIM3 directamente a la salida interna TRGO (bits MMS = 010 en TIM3->CR2) */
	master.MasterOutputTrigger = TIM_TRGO_UPDATE;
	master.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
	if (HAL_TIMEx_MasterConfigSynchronization(&htim3, &master) != HAL_OK) {
		return false;
	}

	/* Configura PC9 como AF2 (TIM3_CH4) para verificar en osciloscopio los 10..40 kHz */
	__HAL_RCC_GPIOC_CLK_ENABLE();
	gpio.Pin = GPIO_PIN_9;
	gpio.Mode = GPIO_MODE_AF_PP;
	gpio.Pull = GPIO_NOPULL;
	gpio.Speed = GPIO_SPEED_FREQ_LOW;
	gpio.Alternate = GPIO_AF2_TIM3;
	HAL_GPIO_Init(GPIOC, &gpio);

	/* Arranca TIM3 (sin IRQ): desde aquí TRGO pulsa continuamente a la frecuencia configurada */
	return HAL_TIM_PWM_Start(&htim3, TIM_CHANNEL_4) == HAL_OK;
}

/* Configura un canal del grupo regular con 15 ciclos de muestreo (+12 ciclos SAR = 27 ciclos @ 25 MHz = 1,08 us/canal). */
static bool adc_configure_channel(uint32_t channel_number, uint32_t rank)
{
	ADC_ChannelConfTypeDef channel = {0};

	channel.Channel = channel_number;                                  /* Canal físico (ADC_CHANNEL_0 o ADC_CHANNEL_1) */
	channel.Rank = rank;                                               /* Posición en la secuencia Scan (1 = primero X, 2 = luego Y) */
	channel.SamplingTime = ADC_SAMPLETIME_15CYCLES;                    /* 2 canales tardan ~2,16 us << 25 us (periodo máx a 40 kHz) */
	return HAL_ADC_ConfigChannel(&hadc1, &channel) == HAL_OK;
}
