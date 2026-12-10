/* Core/common/heartbeat.h — interfaz pública del LED de estado (heartbeat) en PH1 con TIM2 */
#ifndef HEARTBEAT_H
#define HEARTBEAT_H

#include <stdbool.h> /* Define el tipo bool (true/false) devuelto por heartbeat_set_period() */
#include <stdint.h>  /* Define tipos enteros de tamaño fijo como uint32_t */

#define HEARTBEAT_MIN_MS    50U   /* Tiempo mínimo permitido entre conmutaciones del LED (50 ms) */
#define HEARTBEAT_MAX_MS  5000U   /* Tiempo máximo permitido entre conmutaciones del LED (5000 ms) */

/* Configura el pin PH1, inicializa TIM2 y arranca la interrupción periódica cada toggle_ms ms */
void     heartbeat_init(uint32_t toggle_ms);

/* Modifica en ejecución el tiempo entre conmutaciones de PH1 (usado por el comando "blinky <ms>") */
bool     heartbeat_set_period(uint32_t toggle_ms);

/* Retorna el intervalo actual en milisegundos configurado para el LED PH1 */
uint32_t heartbeat_get_period(void);

#endif
