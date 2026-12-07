/* Configura el bus I2C1 en PB8 (SCL) y PB9 (SDA) para compartirlo entre el RTC DS1307 y la LCD PCF8574.
 * Autor: Steven Arley Oquendo Rave
 */
#include "i2c.h"                               /* Prototipo i2c_init(), extern hi2c1 y cabecera HAL */

I2C_HandleTypeDef hi2c1;                       /* Handle global de HAL para I2C1 (compartido por rtc.c y lcd.c) */

/* Configura los parámetros lógicos de I2C1 como Maestro en modo estándar (100 kHz) y direccionamiento de 7 bits. */
bool i2c_init(void)
{
	/* I2C1 corre en el bus APB1 (PCLK1 = 50 MHz) y genera 100 kHz (límite máximo del DS1307 y del PCF8574). */
	hi2c1.Instance = I2C1;                                 /* Asocia el handle al periférico físico I2C1 */
	hi2c1.Init.ClockSpeed = 100000U;                       /* Velocidad estándar 100 kHz (DS1307/PCF8574 no soportan 400 kHz) */
	hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;                /* Ciclo de trabajo (solo aplica en Fast Mode; valor estándar para HAL) */
	hi2c1.Init.OwnAddress1 = 0U;                           /* Dirección propia sin uso porque el STM32 opera solo como Maestro */
	hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;   /* Direcciones de esclavo de 7 bits (HAL espera addr << 1) */
	hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;  /* Sin segunda dirección de esclavo */
	hi2c1.Init.OwnAddress2 = 0U;                           /* Segunda dirección propia deshabilitada STM32 opera solo como Maestro */
	hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;  /* No responde a llamadas generales (dirección 0x00) */
	hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;      /* Permite clock stretching si un esclavo necesita retener SCL */

	/* HAL_I2C_Init() invoca HAL_I2C_MspInit() (relojes, PB8/PB9, NVIC) y calcula CCR/TRISE desde PCLK1 = 50 MHz. */
	return HAL_I2C_Init(&hi2c1) == HAL_OK;
}

/* Vector de interrupción de eventos de I2C1 (START, ADDR, TXE, RXNE, STOP) si se usan transferencias _IT. */
void I2C1_EV_IRQHandler(void)
{
	HAL_I2C_EV_IRQHandler(&hi2c1);                         /* Despacha los eventos de la máquina de estados I2C de HAL */
}

/* Vector de interrupción de errores de I2C1 (NACK/AF, bus error, arbitraje perdido) si se usan transferencias _IT. */
void I2C1_ER_IRQHandler(void)
{
	HAL_I2C_ER_IRQHandler(&hi2c1);                         /* Limpia banderas de error I2C e invoca HAL_I2C_ErrorCallback() */
}

/* Hook invocado automáticamente por HAL_I2C_Init() para configurar relojes, pines open-drain y NVIC de I2C1. */
void HAL_I2C_MspInit(I2C_HandleTypeDef *hi2c)
{
	GPIO_InitTypeDef gpio = {0};                           /* Estructura de configuración GPIO inicializada en ceros */

	/* Este módulo solo configura el periférico I2C1; ignora cualquier otro handle I2C. */
	if (hi2c->Instance != I2C1) {
		return;
	}

	/* 1. Habilitar relojes del puerto GPIOB (pines PB8/PB9) y del periférico I2C1 (en APB1). */
	__HAL_RCC_GPIOB_CLK_ENABLE();
	__HAL_RCC_I2C1_CLK_ENABLE();

	/*
	 * 2. Configurar PB8 (SCL) y PB9 (SDA) en AF4 y Open-Drain:
	 *    - Open-Drain evita cortocircuitos en un bus compartido (solo jalan a GND o sueltan la línea).
	 *    - Sin pull-up interno (~40 kOhm es muy débil); las líneas suben a HIGH mediante pull-ups externos.
	 */
	gpio.Pin = GPIO_PIN_8 | GPIO_PIN_9;                    /* PB8 = I2C1_SCL (reloj), PB9 = I2C1_SDA (datos) */
	gpio.Mode = GPIO_MODE_AF_OD;                           /* Función alternativa open drain (obligatorio en I2C) */
	gpio.Pull = GPIO_NOPULL;                               /* Sin pull-up interno; requiere resistencias pull-up externas */
	gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;                /* Flancos rápidos de bajada para cumplir tiempos del bus */
	gpio.Alternate = GPIO_AF4_I2C1;                        /* AF4 conecta PB8 y PB9 al periférico I2C1 */
	HAL_GPIO_Init(GPIOB, &gpio);                           /* Aplica la configuración a los registros de GPIOB */

	/* 3. Habilitar IRQ de eventos y errores de I2C1 en prioridad 4 (la menor del sistema: UART/DMA=2, TIM2/EXTI=3). */
	HAL_NVIC_SetPriority(I2C1_EV_IRQn, 4U, 0U);
	HAL_NVIC_EnableIRQ(I2C1_EV_IRQn);
	HAL_NVIC_SetPriority(I2C1_ER_IRQn, 4U, 0U);
	HAL_NVIC_EnableIRQ(I2C1_ER_IRQn);
}
