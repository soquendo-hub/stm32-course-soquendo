/* Core/common/system.c — configura el reloj del sistema (100 MHz), la salida MCO1 (PA8) y errores fatales */
#include "stm32f4xx_hal.h"        
#include "system.h"               

/*
 * Configura el pin PA8 como salida de reloj MCO1 para medir las señales internas
 * (HSI, LSE o PLL) en un osciloscopio. Arranca mostrando PLL / 5 = 20 MHz.
 */
static void mco1_init(void)
{
    GPIO_InitTypeDef gpio = {0};                    /* Estructura de configuración GPIO inicializada en ceros */

    __HAL_RCC_GPIOA_CLK_ENABLE();                   /* Habilita el reloj del puerto GPIOA para poder configurar PA8 */
    gpio.Pin       = GPIO_PIN_8;                    /* Selecciona el pin PA8 */
    gpio.Mode      = GPIO_MODE_AF_PP;               /* Función alternativa push-pull */
    gpio.Pull      = GPIO_NOPULL;                   /* Sin pull-up ni pull-down */
    gpio.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;     /* Velocidad máxima */
    gpio.Alternate = GPIO_AF0_MCO;                  /* AF0 conecta PA8 con el multiplexor interno MCO1 del RCC */
    HAL_GPIO_Init(GPIOA, &gpio);                    /* Aplica la configuración a los registros de GPIOA */

    /* Escribe MCO1 y MCO1PRE en RCC->CFGR: saca PLLCLK (100 MHz) dividido por 5 -> 20 MHz en PA8 */
    HAL_RCC_MCOConfig(RCC_MCO1, RCC_MCO1SOURCE_PLLCLK, RCC_MCODIV_5);
}

/*
 * - Enciende HSI (16 MHz) y LSE (32,768 kHz).
 * - Multiplica HSI con el PLL hasta 100 MHz (frecuencia máxima del MCU).
 * - Ajusta los divisores de buses AHB/APB1/APB2 y 3 wait states en Flash.
 * - Habilita la salida de verificación MCO1 en PA8.
 */
void SystemClock_Config(void)
{
    RCC_OscInitTypeDef osc = {0};                   /* Parámetros de osciladores internos/externos y del PLL */
    RCC_ClkInitTypeDef clk = {0};                   /* Parámetros de los buses SYSCLK, HCLK, PCLK1 y PCLK2 */

    /* 1. osciladores: HSI (16 MHz) alimentará el PLL; LSE (32,768 kHz) queda listo para MCO1/RTC */
    osc.OscillatorType      = RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_LSE;
    osc.HSIState            = RCC_HSI_ON;                   /* Enciende el oscilador RC interno HSI de 16 MHz */
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;   /* Usa el valor de calibración de fábrica de HSI (16) */
    osc.LSEState            = RCC_LSE_ON;                   /* Enciende el cristal externo LSE de 32,768 kHz de la placa Nucleo (2X)*/

    /* 2. Configuración del PLL: f_PLL = (HSI / PLLM) * PLLN / PLLP = (16 MHz / 8) * 100 / 2 = 100 MHz */
    osc.PLL.PLLState        = RCC_PLL_ON;           /* Activa el circuito PLL principal */
    osc.PLL.PLLSource       = RCC_PLLSOURCE_HSI;    /* Usa HSI (16 MHz) como reloj de entrada del PLL */
    osc.PLL.PLLM            = 8U;                   /* Divisor de entrada: 16 MHz / 8 = 2 MHz */
    osc.PLL.PLLN            = 100U;                 /* Multiplicador del VCO: 2 MHz x 100 = 200 MHz (dentro del rango 100..432 MHz) */
    osc.PLL.PLLP            = RCC_PLLP_DIV2;        /* Divisor principal: 200 MHz / 2 = 100 MHz para SYSCLK */
    osc.PLL.PLLQ            = 4U;                   /* Divisor auxiliar (USB/SDIO/RNG): 200 MHz / 4 = 50 MHz (no se usa aquí) */
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {        /* Aplica osciladores/PLL y espera las banderas HSIRDY, LSERDY y PLLRDY */
        Error_Handler();                            /* Si algún oscilador o el PLL no estabiliza, detiene el sistema */
    }

    /* 3. Distribución de relojes a la CPU y buses periféricos */
    clk.ClockType      = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK |
                         RCC_CLOCKTYPE_PCLK1  | RCC_CLOCKTYPE_PCLK2; /* Indica qué relojes se van a actualizar */
    clk.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;   /* Conmuta SYSCLK de HSI (16 MHz al reset) hacia el PLL (100 MHz) */
    clk.AHBCLKDivider  = RCC_SYSCLK_DIV1;           /* HCLK = SYSCLK / 1 = 100 MHz (CPU, DMA1/DMA2, GPIO, memoria) */
    clk.APB1CLKDivider = RCC_HCLK_DIV2;             /* PCLK1 = HCLK / 2 = 50 MHz (límite máximo de APB1; timers APB1 reciben 2x = 100 MHz) */
    clk.APB2CLKDivider = RCC_HCLK_DIV1;             /* PCLK2 = HCLK / 1 = 100 MHz (límite máximo de APB2; ADC1 divide esto /4 = 25 MHz) */
    /* FLASH_LATENCY_3 (3 wait states) es obligatorio a 3,3 V entre 90 y 100 MHz; también recalibra SysTick a 1 ms */
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_3) != HAL_OK) {
        Error_Handler();                            /* Si falla la conmutación del reloj o la latencia Flash, detiene la CPU */
    }

    /* 4. Activa la salida física MCO1 en PA8 (inicia con PLL / 5 = 20 MHz) */
    mco1_init();
}

/* Manejador de errores fatales: detiene toda ejecución y congela el heartbeat como señal visual de fallo */
void Error_Handler(void)
{
    __disable_irq();                                /* Deshabilita todas las IRQ : congela TIM2/PH1, UART, DMA y SysTick */
    while (1) {
        /* Bucle infinito intencional: permite inspeccionar con el depurador qué función llamó a Error_Handler() */
    }
}
