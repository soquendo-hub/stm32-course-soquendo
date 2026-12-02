/* Core/common/system.c — configura SYSCLK/MCO1 y maneja errores fatales */
#include "stm32f4xx_hal.h"
#include "system.h"

static void mco1_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();                   //Encender señal de reloj
    gpio.Pin       = GPIO_PIN_8;                    //PA8
    gpio.Mode      = GPIO_MODE_AF_PP;               //Función alternativa + pushpull
    gpio.Pull      = GPIO_NOPULL;                   //No pull up/down
    gpio.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;     //SPEED HIGH
    gpio.Alternate = GPIO_AF0_MCO;                  //Función alternativa AF00 MCO_1
    HAL_GPIO_Init(GPIOA, &gpio);

    HAL_RCC_MCOConfig(RCC_MCO1, RCC_MCO1SOURCE_PLLCLK, RCC_MCODIV_5);
}

void SystemClock_Config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    /* HSI de 16 MHz como entrada PLL y LSE de 32.768 kHz disponible para RTC/MCO1. */
    osc.OscillatorType      = RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_LSE;
    osc.HSIState            = RCC_HSI_ON;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.LSEState            = RCC_LSE_ON;
    osc.PLL.PLLState        = RCC_PLL_ON;
    osc.PLL.PLLSource       = RCC_PLLSOURCE_HSI;
    osc.PLL.PLLM            = 8U;   /* 16 MHz / 8 = 2 MHz para el VCO */
    osc.PLL.PLLN            = 100U; /* 2 MHz x 100 = 200 MHz en el VCO */
    osc.PLL.PLLP            = RCC_PLLP_DIV2;
    osc.PLL.PLLQ            = 4U;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        Error_Handler();
    }

    /* SYSCLK/HCLK = 100 MHz; PCLK1 = 50 MHz y PCLK2 = 100 MHz. */
    clk.ClockType      = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK |
                         RCC_CLOCKTYPE_PCLK1  | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider  = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV2;
    clk.APB2CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_3) != HAL_OK) {
        Error_Handler();
    }

    /* PLLCLK = 100 MHz; MCO1 / 5 entrega 20 MHz por PA8. */
    mco1_init();
}

void Error_Handler(void)
{
    __disable_irq();     /* detiene toda interrupción: el heartbeat se congela, un "CPU atascada" visible */
    while (1) {
        /* quédate aquí; el depurador muestra dónde terminamos */
    }
}
