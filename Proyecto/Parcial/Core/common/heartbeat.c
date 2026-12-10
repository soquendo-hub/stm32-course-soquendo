/* Core/common/heartbeat.c — controla el LED en PH1 con TIM2 por interrupción, independiente del resto de tareas */
#include "stm32f411xe.h"          
#include "stm32f4xx_hal.h"        
#include "heartbeat.h"            
#include "stm32f4xx_hal_gpio.h"   
#include "system.h"               

#define HB_TIM       TIM2         
#define HB_TICK_HZ   10000U       /* 10 kHz -> 1 tick = 0,1 ms (100 us) */
#define HB_LED_PORT  GPIOH        
#define HB_LED_PIN   GPIO_PIN_1   

static TIM_HandleTypeDef htim_hb;       /* Handle HAL de TIM2; static lo restringe a este archivo y lo mantiene vivo en RAM para la ISR */
static volatile uint32_t hb_period_ms;  /* Intervalo vigente entre toggles (en ms); volatile evita optimizaciones indebidas */

/*
 * Calcula la frecuencia real de reloj que recibe TIM2.
 * TIM2 vive en el bus APB1: si el prescaler APB1 es /1 recibe PCLK1,
 * pero si es distinto de /1 (en este proyecto es /2 -> PCLK1 = 50 MHz), el hardware
 * multiplica por 2 el reloj de los timers de APB1 (2 x 50 MHz = 100 MHz).
 */
static uint32_t hb_timer_clock_hz(void)
{
    uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();                  /* Consulta la frecuencia actual del bus APB1 (50 MHz) */
    if ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) { /* Verifica si los bits PPRE1 en RCC_CFGR están en /1 */
        return pclk1;                                         /* Si APB1 = /1, el reloj del timer es igual a PCLK1 */
    }
    return 2U * pclk1;                                        /* Si APB1 != /1 (/2 en este proyecto), el timer recibe 2 x PCLK1 = 100 MHz */
}

/* Inicializa el pin PH1 como salida y configura TIM2 para generar una IRQ cada toggle_ms ms */
void heartbeat_init(uint32_t toggle_ms)
{
    GPIO_InitTypeDef gpio = {0};                              /* Estructura de configuración GPIO inicializada en ceros */

    /* 1. Encender señales de reloj */
    __HAL_RCC_GPIOH_CLK_ENABLE();                             /* Enciende el reloj del puerto GPIOH */
    __HAL_RCC_TIM2_CLK_ENABLE();                              /* Enciende el reloj de TIM2 */

    /* 2. Configuración del pin PH1 como salida digital para manejar el LED */
    gpio.Pin   = HB_LED_PIN;                                  /* Selecciona PH1 */
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;                         /* Salida push-pull: 3,3 V en alto y GND en bajo */
    gpio.Pull  = GPIO_NOPULL;                                 /* Sin resistencias pull-up/down internas */
    gpio.Speed = GPIO_SPEED_FREQ_LOW;                         /* baja velocidad */
    HAL_GPIO_Init(HB_LED_PORT, &gpio);                        /* Escribe la configuración en los registros de GPIOH (MODER, OTYPER, PUPDR, OSPEEDR) */

    /* 3. Configuración del TIM2 para disparar un evento cada toggle_ms milisegundos */
    hb_period_ms = toggle_ms;                                                   /* Guarda el intervalo inicial (250 ms desde main.c) */
    htim_hb.Instance               = HB_TIM;                                    /* Apunta el handle de HAL a la dirección de TIM2 */
    htim_hb.Init.Prescaler         = (hb_timer_clock_hz() / HB_TICK_HZ) - 1U;   /* PSC = (100 MHz / 10 kHz) - 1 = 9999 -> CNT suma 1 cada 0,1 ms */
    htim_hb.Init.CounterMode       = TIM_COUNTERMODE_UP;                        /* CNT cuenta en forma ascendente */
    htim_hb.Init.Period            = (toggle_ms * (HB_TICK_HZ / 1000U)) - 1U;   /* ARR = (toggle_ms * 10) - 1; para 250 ms -> ARR = 2499 (2500 ticks = 250 ms) */
    htim_hb.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;                    /* Sin división */
    htim_hb.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;             /* Precarga encendida */
    if (HAL_TIM_Base_Init(&htim_hb) != HAL_OK) {                            /* Carga PSC, ARR y CR1 en TIM2 y dispara un evento de actualización inicial */
        Error_Handler();                                                        /* Si la configuración falla, deshabilita IRQ y congela la CPU */
    }

    /* 4. Configuración de la interrupción en el NVIC y arranque del conteo de TIM2 */
    HAL_NVIC_SetPriority(TIM2_IRQn, 3, 0);              /* Prioridad 3 (menor que UART/DMA en 2, mayor que I2C en 4) */
    HAL_NVIC_EnableIRQ(TIM2_IRQn);                                                  /* Habilita en el NVIC que la CPU atienda interrupciones de TIM2 */
    if (HAL_TIM_Base_Start_IT(&htim_hb) != HAL_OK) {                                /* Activa la interrupción de actualización (UIE en DIER) y enciende el contador (CEN en CR1) */
        Error_Handler();                                                                    /* Si no pudo arrancar, congela el sistema */
    }
}

/* Cambia en tiempo de ejecución el periodo de conmutación de PH1 (invocado por "blinky <ms>") */
bool heartbeat_set_period(uint32_t toggle_ms)
{
    if ((toggle_ms < HEARTBEAT_MIN_MS) || (toggle_ms > HEARTBEAT_MAX_MS)) {         /* está por fuera del rango? [50, 5000] ms */
        return false;                                                               /* False para rechazar el cambio */
    }
    hb_period_ms = toggle_ms;                                                       /* Actualiza la variable de estado con el nuevo intervalo en ms */
    __HAL_TIM_SET_AUTORELOAD(&htim_hb, (toggle_ms * (HB_TICK_HZ / 1000U)) - 1U);    /* Escribe el nuevo ARR; con la precarga activa entra al terminar el ciclo actual */
    return true;                                                                    /* True para informar que el periodo se actualizó correctamente */
}

/* Devuelve el intervalo actual en milisegundos entre cambios de estado de PH1 */
uint32_t heartbeat_get_period(void)
{
    return hb_period_ms;                                      /* Retorna el valor almacenado sin tocar registros del hardware */
}

/* ---- Manejador de interrupción y callback de la HAL  ---- */

/* Vector de interrupción de TIM2: la CPU salta aquí automáticamente cada vez que CNT alcanza ARR */
void TIM2_IRQHandler(void)
{
    HAL_TIM_IRQHandler(&htim_hb);                             /* Verifica TIM2->SR, limpia la bandera de actualización UIF y despacha el callback */
}

/* Callback invocado por HAL_TIM_IRQHandler() cuando se completa el periodo de algún temporizador */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == HB_TIM) {                           /* Confirma que la interrupción proviene de TIM2 y no de otro timer */
        HAL_GPIO_TogglePin(HB_LED_PORT, HB_LED_PIN);          /* Invierte el estado de PH1 (0->1 o 1->0) usando BSRR: a 250 ms da un ciclo completo de 500 ms (2 Hz) */
    }
}
