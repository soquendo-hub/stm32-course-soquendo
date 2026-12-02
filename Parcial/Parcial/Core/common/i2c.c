/* Configura I2C1 en PB8/PB9 para compartirlo entre periféricos del parcial.
 * Autor: Steven Arley Oquendo Rave
 */
#include "i2c.h"

I2C_HandleTypeDef hi2c1;

bool i2c_init(void)
{
	/* I2C1 trabaja en estándar a 100 kHz; PB8/PB9 requieren pull-ups externos. */
	hi2c1.Instance = I2C1;
	hi2c1.Init.ClockSpeed = 100000U;
	hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;
	hi2c1.Init.OwnAddress1 = 0U;
	hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
	hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
	hi2c1.Init.OwnAddress2 = 0U;
	hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
	hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;

	/* HAL_I2C_Init llama a HAL_I2C_MspInit para configurar GPIO y relojes. */
	return HAL_I2C_Init(&hi2c1) == HAL_OK;
}

/* La HAL procesa las fases de evento y error de la transmisión I2C no bloqueante. */
void I2C1_EV_IRQHandler(void)
{
	HAL_I2C_EV_IRQHandler(&hi2c1);
}

void I2C1_ER_IRQHandler(void)
{
	HAL_I2C_ER_IRQHandler(&hi2c1);
}

/* HAL llama este hook al inicializar el handle de I2C1. */
void HAL_I2C_MspInit(I2C_HandleTypeDef *hi2c)
{
	GPIO_InitTypeDef gpio = {0};

	if (hi2c->Instance != I2C1) {
		return;
	}

	/* Habilitar los relojes del periférico y del puerto que contiene PB8/PB9. */
	__HAL_RCC_GPIOB_CLK_ENABLE();
	__HAL_RCC_I2C1_CLK_ENABLE();

	/* Conectar PB8=SCL y PB9=SDA a AF4, open-drain y sin pull-up interno. */
	gpio.Pin = GPIO_PIN_8 | GPIO_PIN_9;
	gpio.Mode = GPIO_MODE_AF_OD;
	gpio.Pull = GPIO_NOPULL;
	gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
	gpio.Alternate = GPIO_AF4_I2C1;
	HAL_GPIO_Init(GPIOB, &gpio);

	/* I2C usa IRQ para enviar el framebuffer sin bloquear el ciclo de aplicación. */
	HAL_NVIC_SetPriority(I2C1_EV_IRQn, 4U, 0U);
	HAL_NVIC_EnableIRQ(I2C1_EV_IRQn);
	HAL_NVIC_SetPriority(I2C1_ER_IRQn, 4U, 0U);
	HAL_NVIC_EnableIRQ(I2C1_ER_IRQn);
}
