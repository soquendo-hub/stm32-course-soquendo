/* Core/common/heartbeat.c — LED de estado en PH1 controlado por TIM2 por interrupción
 * Autor: Steven Arley Oquendo Rave
 *
 * Se usa TIM2 específicamente para dejar libres TIM1, TIM3 y TIM4 a los 3 encoders hardware.
 */
#include "stm32f411xe.h"
#include "stm32f4xx_hal.h"
#include "heartbeat.h"
#include "system.h"

#define HB_TIM       TIM2
#define HB_TICK_HZ   10000U      /* 10 kHz -> 1 tick = 0.1 ms (100 us) */
#define HB_LED_PORT  GPIOH
#define HB_LED_PIN   GPIO_PIN_1

static TIM_HandleTypeDef htim_hb;
static volatile uint32_t hb_period_ms;

/* TIM2 vive en APB1: si APB1 prescaler != /1 (aquí /2 -> 50 MHz), los timers APB1 reciben 2 x PCLK1 = 100 MHz */
static uint32_t hb_timer_clock_hz(void)
{
    uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();
    if ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) {
        return pclk1;
    }
    return 2U * pclk1;
}

/* Inicializa PH1 como salida push-pull y arranca TIM2 para conmutar el LED cada toggle_ms ms */
void heartbeat_init(uint32_t toggle_ms)
{
    GPIO_InitTypeDef gpio = {0};

    /* 1. Habilitar relojes de GPIOH (PH1) y TIM2 (APB1) */
    __HAL_RCC_GPIOH_CLK_ENABLE();
    __HAL_RCC_TIM2_CLK_ENABLE();

    /* 2. Configurar PH1 como salida digital push-pull */
    gpio.Pin   = HB_LED_PIN;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(HB_LED_PORT, &gpio);

    /* 3. Configurar TIM2 a 10 kHz (PSC = 9999 a 100 MHz) y ARR para disparar cada toggle_ms */
    hb_period_ms = toggle_ms;
    htim_hb.Instance               = HB_TIM;
    htim_hb.Init.Prescaler         = (hb_timer_clock_hz() / HB_TICK_HZ) - 1U;
    htim_hb.Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim_hb.Init.Period            = (toggle_ms * (HB_TICK_HZ / 1000U)) - 1U;
    htim_hb.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim_hb.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
    if (HAL_TIM_Base_Init(&htim_hb) != HAL_OK) {
        Error_Handler();
    }

    /* 4. Prioridad 3 en NVIC (debajo de I2S DMA=1 y UART/DMA=2; arriba de I2C=4) */
    HAL_NVIC_SetPriority(TIM2_IRQn, 3U, 0U);
    HAL_NVIC_EnableIRQ(TIM2_IRQn);
    if (HAL_TIM_Base_Start_IT(&htim_hb) != HAL_OK) {
        Error_Handler();
    }
}

/* Cambia el intervalo de parpadeo en ejecución dentro del rango [HEARTBEAT_MIN_MS, HEARTBEAT_MAX_MS] */
bool heartbeat_set_period(uint32_t toggle_ms)
{
    if ((toggle_ms < HEARTBEAT_MIN_MS) || (toggle_ms > HEARTBEAT_MAX_MS)) {
        return false;
    }
    hb_period_ms = toggle_ms;
    __HAL_TIM_SET_AUTORELOAD(&htim_hb, (toggle_ms * (HB_TICK_HZ / 1000U)) - 1U);
    return true;
}

uint32_t heartbeat_get_period(void)
{
    return hb_period_ms;
}

/* Vector de interrupción de TIM2 */
void TIM2_IRQHandler(void)
{
    HAL_TIM_IRQHandler(&htim_hb);
}

/* Callback HAL invocado al completar cada periodo del timer */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == HB_TIM) {
        HAL_GPIO_TogglePin(HB_LED_PORT, HB_LED_PIN);
    }
}
