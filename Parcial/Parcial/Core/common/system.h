/* Core/common/system.h */
#ifndef SYSTEM_H
#define SYSTEM_H

/* Configura HSI + LSE, SYSCLK a 100 MHz y MCO1 en PA8. */
void SystemClock_Config(void);
void Error_Handler(void);   /* deshabilita las interrupciones y se queda en bucle infinito */

#endif
