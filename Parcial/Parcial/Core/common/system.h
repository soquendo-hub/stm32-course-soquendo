/* Core/common/system.h — interfaz de configuración del árbol de relojes, MCO1 y manejo de errores fatales */
#ifndef SYSTEM_H
#define SYSTEM_H

/* Configura HSI (16 MHz), LSE (32,768 kHz), PLL a 100 MHz, buses AHB/APB y la salida MCO1 en PA8 */
void SystemClock_Config(void);

/* Deshabilita las interrupciones y detiene la CPU en un bucle infinito (congela el LED PH1) */
void Error_Handler(void);

#endif
