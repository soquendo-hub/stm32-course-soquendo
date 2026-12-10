/* Core/common/system.c — reloj del sistema a 100 MHz (HSI -> PLL) y manejador de errores fatales
 * Autor: Steven Arley Oquendo Rave
 *
 * NOTA:
 * - No se habilita HSE para dejar PH1 disponible como GPIO de salida (LED heartbeat).
 * - No se habilita MCO1 en PA8 para dejar PA8 libre para el Encoder 3 (TIM1_CH1).
 * - En la Etapa 2 se añadirá la configuración del PLLI2S para el reloj de audio I2S2.
 */
#include "stm32f4xx_hal.h"
#include "stm32f4xx_hal_rcc_ex.h"
#include "system.h"

/*
 * Configura el reloj principal del STM32F411 a su frecuencia máxima (100 MHz):
 *   f_VCO    = (HSI / PLLM) * PLLN = (16 MHz / 8) * 100 = 200 MHz  (rango válido: 100..432 MHz)
 *   SYSCLK   = f_VCO / PLLP        = 200 MHz / 2        = 100 MHz  (máximo del STM32F411)
 *   HCLK     = SYSCLK / 1          = 100 MHz  (CPU, DMA1/DMA2, GPIO, SRAM)
 *   PCLK1    = HCLK / 2            =  50 MHz  (máximo APB1; los timers APB1 reciben 2 x PCLK1 = 100 MHz)
 *   PCLK2    = HCLK / 1            = 100 MHz  (máximo APB2; los timers APB2 reciben 100 MHz)
 */
void SystemClock_Config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    /* 1. Asegurar escala de voltaje 1 (obligatoria para operar entre 84 MHz y 100 MHz en STM32F411) */
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    /* 2. Encender HSI (16 MHz interno) y configurar el PLL principal a 100 MHz */
    osc.OscillatorType      = RCC_OSCILLATORTYPE_HSI;
    osc.HSIState            = RCC_HSI_ON;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.PLL.PLLState        = RCC_PLL_ON;
    osc.PLL.PLLSource       = RCC_PLLSOURCE_HSI;
    osc.PLL.PLLM            = 8U;               /* 16 MHz / 8 = 2 MHz a la entrada del VCO (mínimo jitter) */
    osc.PLL.PLLN            = 100U;             /* 2 MHz * 100 = 200 MHz en el VCO */
    osc.PLL.PLLP            = RCC_PLLP_DIV2;    /* 200 MHz / 2 = 100 MHz para SYSCLK */
    osc.PLL.PLLQ            = 4U;               /* 200 MHz / 4 = 50 MHz (reloj auxiliar USB/SDIO, no usado) */
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        Error_Handler();
    }

    /* 3. Conmutar SYSCLK al PLL y aplicar los divisores de buses + 3 wait states en Flash (90..100 MHz a 3.3 V) */
    clk.ClockType      = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK |
                         RCC_CLOCKTYPE_PCLK1  | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider  = RCC_SYSCLK_DIV1;       /* HCLK  = 100 MHz */
    clk.APB1CLKDivider = RCC_HCLK_DIV2;         /* PCLK1 =  50 MHz (timers APB1 = 100 MHz) */
    clk.APB2CLKDivider = RCC_HCLK_DIV1;         /* PCLK2 = 100 MHz (timers APB2 = 100 MHz) */
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_3) != HAL_OK) {
        Error_Handler();
    }

    /* 4. Configurar PLLI2S: encender el PLL dedicado de audio a 135.5MHz*/
    RCC_PeriphCLKInitTypeDef periph_clk = {0};

    periph_clk.PeriphClockSelection = RCC_PERIPHCLK_I2S;    //CLK I2S
    periph_clk.PLLI2S.PLLI2SM = 16U;                        //16MHz / 16 = 1MHz
    periph_clk.PLLI2S.PLLI2SN = 271u;                       //1MHz * 271 = 271MHz
    periph_clk.PLLI2S.PLLI2SR = 2U;                         //271MHz / 2 = 135.5MHz
    if (HAL_RCCEx_PeriphCLKConfig(&periph_clk) != HAL_OK) 
    {
        Error_Handler();
    }
}

/* Manejador de errores fatales: deshabilita IRQ (congela el LED PH1) y detiene la CPU */
void Error_Handler(void)
{
    __disable_irq();
    while (1) {
        /* Inspeccionar con el depurador qué llamada llegó hasta aquí */
    }
}
