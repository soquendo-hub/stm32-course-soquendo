/*
 * @file    main.c
 * @author  Steven Arley Oquendo Rave
 * @brief   Arranque fijo del proyecto y guía de montaje del parcial.
 *
 * MAPEO DE PINES Y MONTAJE
 * ------------------------
 * NUCLEO-F411RE:
 *
 *   PA2  USART2_TX  -> RX del adaptador/terminal serial (115200, 8N1).
 *   PA3  USART2_RX  <- TX del adaptador/terminal serial.
 *   GND             -> GND común del adaptador serial y de los módulos.
 *
 *   PA0  ADC1_IN0    <- eje X del joystick (0..3.3 V).
 *   PA1  ADC1_IN1    <- eje Y del joystick (0..3.3 V).
 *   PB5  EXTI5       <- pulsador SW del joystick a GND; pull-up interno activo.
 *   3V3/GND         -> alimentación y referencia común del joystick.
 *   No permitir que PA0/PA1 reciban una tensión mayor que VDDA.
 *
 *   PB8  I2C1_SCL   -> SCL del Tiny RTC DS1307 y del backpack PCF8574.
 *   PB9  I2C1_SDA   <-> SDA del Tiny RTC DS1307 y del backpack PCF8574.
 *   GND             -> tierra común de la Nucleo y de los módulos I2C.
 *   La LCD 2004A usa un backpack PCF8574, normalmente en 0x20..0x27 o
 *   0x38..0x3F. RTC y LCD comparten SCL/SDA en paralelo; bus a 100 kHz.
 *   Verificar la tensión admitida por el módulo LCD/backpack. Si se alimenta
 *   a 5 V, comprobar que sus pull-ups I2C no eleven SDA/SCL a 5 V; la Nucleo
 *   requiere señales compatibles con 3.3 V o adaptación de nivel.
 *   El DS1307 original requiere VCC de 4.5 a 5.5 V; verificar el regulador del
 *   módulo. Sus pull-ups no deben elevar el bus a 5 V sin revisar compatibilidad;
 *   usar pull-ups a 3V3 o adaptación de nivel hacia la Nucleo.
 *
 *   PB6  TIM4_CH1  -> señal PWM del servo (50 Hz, pulso de 1 a 2 ms).
 *   GND             -> tierra común entre NUCLEO y fuente del servo.
 *   Para mover un servo real, usar una fuente adecuada para el motor; no
 *   alimentarlo desde el pin 3V3 de la NUCLEO.
 *
 *   PA8  MCO1       -> salida de reloj para medir con osciloscopio/frecuencímetro.
 *   PC9  TIM3_CH4  -> salida PWM de verificación del rate ADC (50% de duty).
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

    /* Inicia el heartbeat compartido; PH1 cambia cada 250 ms (parpadeo de 2 Hz). */
    heartbeat_init(250U);

    /* Inicializa una sola vez la aplicación que APP seleccionó en CMake. */
    app_init();

    while (1) {
        /* Ejecuta continuamente el ciclo de la aplicación seleccionada. */
        app_loop();
    }
}
   
