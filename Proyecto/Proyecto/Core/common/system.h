/* Core/common/system.h — configuración del árbol de relojes (100 MHz) y manejo de errores fatales */
#ifndef SYSTEM_H
#define SYSTEM_H

/* Configura HSI (16 MHz) -> PLL a 100 MHz y los buses AHB (100 MHz), APB1 (50 MHz) y APB2 (100 MHz) */
void SystemClock_Config(void);

/* Deshabilita interrupciones y detiene la CPU en bucle infinito (congela el LED PH1) */
void Error_Handler(void);

#endif /* SYSTEM_H */
