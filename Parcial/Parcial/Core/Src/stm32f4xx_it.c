/*
 * stm32f4xx_it.c
 * Rutinas de servicio de interrupción del núcleo Cortex-M4
 * Autor: Steven Arley Oquendo Rave
 */

#include "stm32f4xx_hal.h"

/* Manejador de SysTick (1 kHz = cada 1 ms): alimenta HAL_GetTick(), HAL_Delay() y timeouts */
void SysTick_Handler(void)
{
    HAL_IncTick(); /* Incrementa en 1 el contador global uwTick de la HAL */
}


