/* Core/common/i2c.c — bus I2C1 en PB8 (SCL) y PB9 (SDA) a 400 kHz para OLED SH1106
 * Autor: Steven Arley Oquendo Rave
 */
#include "i2c.h"

I2C_HandleTypeDef hi2c1;

/* Configura I2C1 en Fast Mode (400 kHz) sobre APB1 (PCLK1 = 50 MHz) */
bool i2c_init(void)
{
    hi2c1.Instance             = I2C1;
    hi2c1.Init.ClockSpeed      = 400000U;                 /* 400 kHz soportado por SH1106 (~3 ms/página) */
    hi2c1.Init.DutyCycle       = I2C_DUTYCYCLE_2;
    hi2c1.Init.OwnAddress1     = 0U;
    hi2c1.Init.AddressingMode  = I2C_ADDRESSINGMODE_7BIT;
    hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    hi2c1.Init.OwnAddress2     = 0U;
    hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    hi2c1.Init.NoStretchMode   = I2C_NOSTRETCH_DISABLE;

    return HAL_I2C_Init(&hi2c1) == HAL_OK;
}

void I2C1_EV_IRQHandler(void)
{
    HAL_I2C_EV_IRQHandler(&hi2c1);
}

void I2C1_ER_IRQHandler(void)
{
    HAL_I2C_ER_IRQHandler(&hi2c1);
}

void HAL_I2C_MspInit(I2C_HandleTypeDef *hi2c)
{
    GPIO_InitTypeDef gpio = {0};

    if (hi2c->Instance != I2C1) {
        return;
    }

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_I2C1_CLK_ENABLE();

    /* PB8 = I2C1_SCL, PB9 = I2C1_SDA en AF04 Open-Drain (obligatorio en I2C) */
    gpio.Pin       = GPIO_PIN_8 | GPIO_PIN_9;
    gpio.Mode      = GPIO_MODE_AF_OD;
    gpio.Pull      = GPIO_PULLUP;
    gpio.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    gpio.Alternate = GPIO_AF4_I2C1;
    HAL_GPIO_Init(GPIOB, &gpio);

    /* Prioridad 4 (la menor del sistema: Audio DMA=1, UART=2, TIM2=3, I2C=4) */
    HAL_NVIC_SetPriority(I2C1_EV_IRQn, 4U, 0U);
    HAL_NVIC_EnableIRQ(I2C1_EV_IRQn);
    HAL_NVIC_SetPriority(I2C1_ER_IRQn, 4U, 0U);
    HAL_NVIC_EnableIRQ(I2C1_ER_IRQn);
}
