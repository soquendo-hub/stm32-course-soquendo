/* Genera señal PWM estándar de 50 Hz (periodo 20 ms, pulso 0,5..2,5 ms para SG90) en TIM4_CH1 (PB6).
 * Autor: Steven Arley Oquendo Rave
 */
#include "stm32f4xx_hal.h"         /* Cabecera HAL para TIM4, GPIOB y macros __HAL_TIM_* */
#include "servo.h"                 /* Prototipos públicos del módulo servo */

#define SERVO_MAX_ANGLE       180U   /* Ángulo máximo admitido por el servomotor SG90 (0..180 grados) */
#define SERVO_MIN_PULSE_US    500U   /* Ancho de pulso para 0 grados en SG90: 0,5 ms = 500 us (duty 2,5 %) */
#define SERVO_PULSE_RANGE_US  2000U  /* Recorrido total del pulso: 500..2500 us (+2000 us -> 2,5 ms para 180 grados, duty 12,5 %) */
#define SERVO_TIMER_PERIOD    19999U /* ARR = 19999 con 1 tick/us -> 20 000 us = 20 ms = 50 Hz exactos */

static TIM_HandleTypeDef htim4;      /* Handle HAL de TIM4 (static: vive toda la ejecución) */
static bool servo_initialized = false; /* Evita escribir CCR1 antes de que TIM4 esté inicializado */
static bool servo_manual = false;    /* true = control por joystick X (SERVO JOYSTICK ON); false = solo Terminal */
static uint32_t servo_angle = 90U;   /* Último ángulo aplicado en grados (inicia centrado en 90 grados) */

/* Configura TIM4 a 1 MHz (1 us por tick), PWM de 50 Hz en CH1 (PB6) y centra el brazo en 90 grados. */
bool servo_init(void)
{
	GPIO_InitTypeDef gpio = {0};
	TIM_OC_InitTypeDef channel = {0};

	/* 1. TIM4 está en APB1 (PCLK1 = 50 MHz con divisor /2 -> reloj real del timer = 100 MHz). */
	__HAL_RCC_TIM4_CLK_ENABLE();
	htim4.Instance = TIM4;
	htim4.Init.Prescaler = 99U;              /* PSC = 99 -> 100 MHz / (99 + 1) = 1 MHz (1 tick = 1 us exacto) */
	htim4.Init.CounterMode = TIM_COUNTERMODE_UP; /* Cuenta de 0 a 19999 */
	htim4.Init.Period = SERVO_TIMER_PERIOD;  /* 20 000 ticks de 1 us = 20 ms (frecuencia PWM = 50 Hz) */
	htim4.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
	htim4.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE; /* Registro sombra en ARR */
	if (HAL_TIM_PWM_Init(&htim4) != HAL_OK) {
		return false;
	}

	/* 2. Canal 1 en PWM1 polaridad alta: salida HIGH mientras CNT < CCR1, luego LOW el resto de los 20 ms. */
	channel.OCMode = TIM_OCMODE_PWM1;
	channel.Pulse = 1500U;                   /* CCR1 inicial = 1500 us (1,5 ms -> posición central de 90 grados) */
	channel.OCPolarity = TIM_OCPOLARITY_HIGH;
	channel.OCFastMode = TIM_OCFAST_DISABLE;
	if (HAL_TIM_PWM_ConfigChannel(&htim4, &channel, TIM_CHANNEL_1) != HAL_OK) {
		return false;
	}

	/* 3. Conectar PB6 a la función alternativa AF2 correspondiente a TIM4_CH1 (solo señal; servo alimentado a 5 V externos). */
	__HAL_RCC_GPIOB_CLK_ENABLE();
	gpio.Pin = GPIO_PIN_6;
	gpio.Mode = GPIO_MODE_AF_PP;             /* Salida push-pull controlada directamente por TIM4 */
	gpio.Pull = GPIO_NOPULL;
	gpio.Speed = GPIO_SPEED_FREQ_LOW;        /* 50 Hz es baja frecuencia; velocidad baja reduce ruido */
	gpio.Alternate = GPIO_AF2_TIM4;          /* AF2 enlaza PB6 con TIM4_CH1 */
	HAL_GPIO_Init(GPIOB, &gpio);

	/* 4. Arrancar la generación hardware de PWM (no requiere CPU ni interrupciones). */
	if (HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_1) != HAL_OK) {
		return false;
	}

	servo_initialized = true;                /* Habilita servo_set_angle() */
	servo_manual = false;                    /* Arranca en modo Terminal (joystick desactivado) */
	servo_angle = 90U;                       /* Sincroniza el estado en RAM con el pulso inicial de 1500 us */
	return true;
}

/* Mapea linealmente 0..180 grados a 500..2500 us (SG90) en aritmética entera y escribe TIM4->CCR1. */
bool servo_set_angle(uint32_t angle)
{
	uint32_t compare_value;                  /* Ancho del pulso en microsegundos (500..2500) */

	if (!servo_initialized || (angle > SERVO_MAX_ANGLE)) {
		return false;
	}

	/* Regla de tres entera: 0° -> 500 us, 90° -> 1500 us, 180° -> 2500 us (sin flotantes) */
	compare_value = SERVO_MIN_PULSE_US +
		(angle * SERVO_PULSE_RANGE_US) / SERVO_MAX_ANGLE;
	__HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_1, compare_value); /* Actualiza CCR1 en caliente */
	servo_angle = angle;                     /* Guarda el ángulo actual para mostrarlo en la vista LCD SERVO */
	return true;
}

/* Retorna el último ángulo (0..180) aplicado al servomotor. */
uint32_t servo_get_angle(void)
{
	return servo_angle;
}

/* Activa o desactiva el control del servo por el eje X del joystick (usado por SERVO JOYSTICK ON|OFF). */
void servo_set_manual(bool enabled)
{
	servo_manual = enabled;
}

/* Devuelve true si el control por joystick está activo, o false si el control es solo por Terminal. */
bool servo_is_manual(void)
{
	return servo_manual;
}
