/* Core/common/audio.c — salida de audio I2S2 (PB12/PB13/PB15) con DMA1_Stream4 circular ping-pong
 * Autor: Steven Arley Oquendo Rave
 *
 * Etapa 2 (Paso 2.4): inicializa I2S2 + DMA circular y genera un tono senoidal de prueba
 * mediante DDS (acumulador de fase de 32 bits + tabla sine_lut[256]).
 */
#include <math.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "audio.h"
#include "synth.h"
#include "drums.h"
#include "seq.h"
#include "system.h"

#define AUDIO_CHANNELS      2U                                   /* Estéreo: canal L y canal R */
#define AUDIO_HALF_SAMPLES  (AUDIO_HALF_FRAMES * AUDIO_CHANNELS) /* 128 * 2 = 256 int16_t por mitad */
#define AUDIO_BUF_SAMPLES   (AUDIO_HALF_SAMPLES * 2U)            /* 512 int16_t en total (A + B) */
#define AUDIO_LUT_SIZE      256U                                 /* 1 periodo de seno (índice = phase >> 24) */
#define AUDIO_TEST_AMP      6000.0f                              /* ~18 % de 32767: volumen seguro de prueba */
#define AUDIO_TWO_PI        6.28318530718f                       /* 2*pi explícito (compatible con -Wpedantic) */

/* Handles HAL static: viven en RAM durante todo el programa para que las ISR puedan usarlos */
static I2S_HandleTypeDef hi2s2;
static DMA_HandleTypeDef hdma_spi2_tx;

/* Buffer circular ping-pong: [0..255] = Mitad A, [256..511] = Mitad B */
static int16_t audio_buf[AUDIO_BUF_SAMPLES];

/* Tabla de 1 ciclo de seno precalculada al inicio + estado del oscilador DDS de prueba */
static int16_t sine_lut[AUDIO_LUT_SIZE];
static uint32_t test_phase = 0U;
static volatile uint32_t test_phase_inc = 0U;

/* Cuenta cuántas mitades de buffer ha despachado el DMA (~344/s a 44.1 kHz con 128 frames/mitad) */
static volatile uint32_t audio_irq_count = 0U;

/* Prototipos privados */
static void audio_build_sine_lut(void);
static void audio_fill_half(int16_t *dst, uint16_t frames);

/*
 * Configura I2S2 (SPI2) como Master Transmit a 44.1 kHz, 16 bits, estándar Philips, sin MCLK,
 * limpia el buffer en ceros y arranca el DMA1_Stream4 en modo circular continuo.
 */
bool audio_init(void)
{
    hi2s2.Instance            = SPI2;
    hi2s2.Init.Mode           = I2S_MODE_MASTER_TX;
    hi2s2.Init.Standard       = I2S_STANDARD_PHILIPS;
    hi2s2.Init.DataFormat     = I2S_DATAFORMAT_16B;
    hi2s2.Init.MCLKOutput     = I2S_MCLKOUTPUT_DISABLE;          /* MAX98357A no usa MCLK */
    hi2s2.Init.AudioFreq      = I2S_AUDIOFREQ_44K;               /* Usa PLLI2S (135.5 MHz -> 44.108 kHz) */
    hi2s2.Init.CPOL           = I2S_CPOL_LOW;
    hi2s2.Init.ClockSource    = I2S_CLOCK_PLL;                   /* Fuente de reloj: PLLI2S */
    hi2s2.Init.FullDuplexMode = I2S_FULLDUPLEXMODE_DISABLE;      /* Solo transmisión hacia el DAC */

    /* HAL_I2S_Init() invoca automáticamente HAL_I2S_MspInit() (relojes, PB12/PB13/PB15, DMA y NVIC) */
    if (HAL_I2S_Init(&hi2s2) != HAL_OK) {
        return false;
    }

    /* Precalcula la tabla de seno una sola vez antes de activar las interrupciones de audio */
    audio_build_sine_lut();

    /* Arranca con silencio para evitar clics o ruido basura al encender el amplificador */
    memset(audio_buf, 0, sizeof audio_buf);

    /* En formato 16 bits, Size es la cantidad de half-words (512 int16_t), NO bytes */
    return HAL_I2S_Transmit_DMA(&hi2s2, (uint16_t *)audio_buf, AUDIO_BUF_SAMPLES) == HAL_OK;
}

/* Fija la frecuencia del tono senoidal de prueba (0 Hz = silencio) usando phase_inc = freq * 2^32 / fs */
void audio_set_test_tone(uint32_t freq_hz)
{
    if (freq_hz == 0U) {
        test_phase_inc = 0U;
        return;
    }

    test_phase_inc = (uint32_t)(((uint64_t)freq_hz << 32U) / AUDIO_SAMPLE_RATE_HZ);
}

uint32_t audio_get_irq_count(void)
{
    return audio_irq_count;
}

/* ---- Hook MSP, vector DMA y callbacks ping-pong de HAL ---- */

/* Configura relojes, pines AF05, DMA1_Stream4 (Canal 0) y NVIC prioridad 1 para I2S2 */
void HAL_I2S_MspInit(I2S_HandleTypeDef *hi2s)
{
    GPIO_InitTypeDef gpio = {0};

    if (hi2s->Instance != SPI2) {
        return;
    }

    /* 1. Encender relojes de SPI2/I2S2 (APB1), GPIOB (PB12/PB13/PB15) y DMA1 */
    __HAL_RCC_SPI2_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();

    /* 2. PB12 = I2S2_WS (LRC), PB13 = I2S2_CK (BCLK), PB15 = I2S2_SD (DIN) en AF05 */
    gpio.Pin       = GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_15;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_NOPULL;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF5_SPI2;
    HAL_GPIO_Init(GPIOB, &gpio);

    /* 3. DMA1_Stream4 Canal 0: RAM (audio_buf) -> SPI2->DR en modo circular de 16 bits */
    hdma_spi2_tx.Instance                 = DMA1_Stream4;
    hdma_spi2_tx.Init.Channel             = DMA_CHANNEL_0;
    hdma_spi2_tx.Init.Direction           = DMA_MEMORY_TO_PERIPH;
    hdma_spi2_tx.Init.PeriphInc           = DMA_PINC_DISABLE;        /* Siempre escribe en SPI2->DR */
    hdma_spi2_tx.Init.MemInc              = DMA_MINC_ENABLE;         /* Avanza por audio_buf[] */
    hdma_spi2_tx.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD; /* 16 bits por muestra */
    hdma_spi2_tx.Init.MemDataAlignment    = DMA_MDATAALIGN_HALFWORD; /* 16 bits (int16_t) */
    hdma_spi2_tx.Init.Mode                = DMA_CIRCULAR;            /* Al llegar a 511 vuelve solo a 0 */
    hdma_spi2_tx.Init.Priority            = DMA_PRIORITY_VERY_HIGH;  /* Máxima prioridad en el bus DMA */
    hdma_spi2_tx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;
    if (HAL_DMA_Init(&hdma_spi2_tx) != HAL_OK) {
        Error_Handler();
    }
    __HAL_LINKDMA(hi2s, hdmatx, hdma_spi2_tx);

    /* 4. Prioridad 1 en NVIC (por encima de UART/DMA=2, TIM2=3 e I2C=4 para cero cortes de audio) */
    HAL_NVIC_SetPriority(DMA1_Stream4_IRQn, 1U, 0U);
    HAL_NVIC_EnableIRQ(DMA1_Stream4_IRQn);
}

/* Vector de interrupción de DMA1_Stream4 (SPI2_TX) */
void DMA1_Stream4_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_spi2_tx);
}

/* El DMA terminó de enviar la Mitad A y ya está leyendo la Mitad B -> rellenamos Mitad A */
void HAL_I2S_TxHalfCpltCallback(I2S_HandleTypeDef *hi2s)
{
    if (hi2s->Instance == SPI2) {
        audio_irq_count++;
        audio_fill_half(&audio_buf[0], AUDIO_HALF_FRAMES);
    }
}

/* El DMA terminó de enviar la Mitad B y volvió solo a la Mitad A -> rellenamos Mitad B */
void HAL_I2S_TxCpltCallback(I2S_HandleTypeDef *hi2s)
{
    if (hi2s->Instance == SPI2) {
        audio_irq_count++;
        audio_fill_half(&audio_buf[AUDIO_HALF_SAMPLES], AUDIO_HALF_FRAMES);
    }
}

/* Precalcula 1 periodo de onda senoidal en sine_lut[256] usando sinf() al arrancar */
static void audio_build_sine_lut(void)
{
    for (uint32_t i = 0U; i < AUDIO_LUT_SIZE; i++) {
        float angle = (AUDIO_TWO_PI * (float)i) / (float)AUDIO_LUT_SIZE;
        sine_lut[i] = (int16_t)(sinf(angle) * AUDIO_TEST_AMP);
    }
}

/* Rellena 'frames' pares estéreo: usa el tono de prueba si está activo, o el motor synth */
static void audio_fill_half(int16_t *dst, uint16_t frames)
{
    uint32_t inc = test_phase_inc;

    if (inc == 0U) {
        seq_process_block(frames);
        synth_render(dst, frames);
        drums_mix_add(dst, frames);
        return;
    }

    for (uint16_t i = 0U; i < frames; i++) {
        int16_t sample = sine_lut[test_phase >> 24U];
        test_phase += inc;

        dst[2U * i]        = sample; /* Canal Izquierdo (L) */
        dst[(2U * i) + 1U] = sample; /* Canal Derecho (R) */
    }
}
