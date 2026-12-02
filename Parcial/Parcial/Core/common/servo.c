/* Genera PWM de 50 Hz en TIM4_CH1 para el servomotor de PB6.
 * Autor: Steven Arley Oquendo Rave
 */
#include "stm32f4xx_hal.h"
#include "servo.h"

#define SERVO_MAX_ANGLE       180U
#define SERVO_MIN_PULSE_US    1000U
#define SERVO_PULSE_RANGE_US  1000U
#define SERVO_TIMER_PERIOD    19999U

static TIM_HandleTypeDef htim4;
static bool servo_initialized = false;
static bool servo_manual = false;
static uint32_t servo_angle = 90U;

/* Configura timer y pin, y arranca el PWM inicialmente en el centro. */
bool servo_init(void)
{
	GPIO_InitTypeDef gpio = {0};
	TIM_OC_InitTypeDef channel = {0};

	/* TIM4 está en APB1; con PCLK1=50 MHz y divisor APB1=2 recibe 100 MHz. */
	__HAL_RCC_TIM4_CLK_ENABLE();
	htim4.Instance = TIM4;
	htim4.Init.Prescaler = 99U;              /* 100 MHz / (99 + 1) = 1 MHz */
	htim4.Init.CounterMode = TIM_COUNTERMODE_UP;
	htim4.Init.Period = SERVO_TIMER_PERIOD;   /* 20 000 ticks de 1 us = 20 ms */
	htim4.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
	htim4.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
	if (HAL_TIM_PWM_Init(&htim4) != HAL_OK) {
		return false;
	}

	/* Canal 1 en PWM1 y polaridad alta: el pulso comienza al iniciar el periodo. */
	channel.OCMode = TIM_OCMODE_PWM1;
	channel.Pulse = 1500U;
	channel.OCPolarity = TIM_OCPOLARITY_HIGH;
	channel.OCFastMode = TIM_OCFAST_DISABLE;
	if (HAL_TIM_PWM_ConfigChannel(&htim4, &channel, TIM_CHANNEL_1) != HAL_OK) {
		return false;
	}

	/* PB6 toma la función alternativa AF2 correspondiente a TIM4_CH1. */
	__HAL_RCC_GPIOB_CLK_ENABLE();
	gpio.Pin = GPIO_PIN_6;
	gpio.Mode = GPIO_MODE_AF_PP;
	gpio.Pull = GPIO_NOPULL;
	gpio.Speed = GPIO_SPEED_FREQ_LOW;
	gpio.Alternate = GPIO_AF2_TIM4;
	HAL_GPIO_Init(GPIOB, &gpio);

	if (HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_1) != HAL_OK) {
		return false;
	}

	servo_initialized = true;
	servo_manual = false;
	servo_angle = 90U;
	return true;
}

/* Mapea 0..180 grados linealmente a pulsos de 1.0..2.0 ms. */
bool servo_set_angle(uint32_t angle)
{
	uint32_t compare_value;

	if (!servo_initialized || (angle > SERVO_MAX_ANGLE)) {
		return false;
	}

	compare_value = SERVO_MIN_PULSE_US +
		(angle * SERVO_PULSE_RANGE_US) / SERVO_MAX_ANGLE;
	__HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_1, compare_value);
	servo_angle = angle;
	return true;
}

/* Retorna el último ángulo aplicado al canal PWM. */
uint32_t servo_get_angle(void)
{
	return servo_angle;
}

/* Guarda el modo manual; el control manual se integrará en la siguiente etapa. */
void servo_set_manual(bool enabled)
{
	servo_manual = enabled;
}

/* Permite a la aplicación consultar el estado de la bandera manual. */
bool servo_is_manual(void)
{
	return servo_manual;
}
