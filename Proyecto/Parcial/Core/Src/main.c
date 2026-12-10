/*
 * @file    main.c
 * @author  Steven Arley Oquendo Rave
 * @brief   Examen
 *
 * MAPEO DE PINES Y MONTAJE
 * ------------------------
 *
 *   PA2  USART2_TX  -> RX (115200, 8N1).
 *   PA3  USART2_RX  <- TX 
 *
 *   PA0  ADC1_IN0    <- eje X del joystick (0..3.3 V).
 *   PA1  ADC1_IN1    <- eje Y del joystick (0..3.3 V).
 *   PB5  EXTI5       <- pulsador SW del joystick 
 *
 *   BUS I2C:
 *   PB8  I2C1_SCL   -> SCL del Tiny RTC DS1307 y del I2C backpack PCF8574 del LCD
 *   PB9  I2C1_SDA   <-> SDA del Tiny RTC DS1307 y del backpack PCF8574.
 *
 *
 *   PB6  TIM4_CH1  -> señal PWM del servo SG90 (50 Hz, pulso de 0.5 a 2.5 ms).
 *
 *   PA8  MCO1       -> salida de reloj para medir con osciloscopio
 *
 *   PC9  TIM3_CH4  -> salida PWM de verificación del rate ADC (50% de duty).
 *
 *   PH1              -> LED heartbeat, conmutado por TIM2 cada 250 ms.
 *
 * RELOJ
 * -----
 * HSI = 16 MHz; PLL genera SYSCLK/HCLK = 100 MHz.
 * APB1 = 50 MHz (los timers APB1 reciben 100 MHz); APB2 = 100 MHz.
 * LSE = 32.768 kHz. MCO1 inicia con PLL / 5 = 20 MHz.
 * TIM3 genera TRGO para el ADC a 20 kHz inicialmente; ADC1 escanea X y luego Y.
 *
 * ORDEN DE INICIO
 * ---------------
 * main() solo inicializa HAL, reloj y heartbeat; luego delega en la
 * aplicación seleccionada por APP en CMake.
 */

#include "stm32f4xx_hal.h"
#include "system.h"
#include "heartbeat.h"
#include "app.h"

int main(void)
{
    /* Inicializa los servicios básicos de HAL, incluido el tick de SysTick. */
    HAL_Init();

    /* Configura SYSCLK/HCLK a 100 MHz, buses, LSE y salida MCO1. */
    SystemClock_Config();

    /* Inicia el heartbeat; PH1 cambia cada 250 ms . */
    heartbeat_init(250U);

    /* Inicializa una sola vez la aplicación que APP seleccionó en CMake. */
    app_init();

    while (1) {
        /* Ejecuta continuamente el ciclo de la aplicación seleccionada. */
        app_loop();
    }
}
   
