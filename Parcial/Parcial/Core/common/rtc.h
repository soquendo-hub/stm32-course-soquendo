/* Interfaz del reloj de tiempo real externo Tiny RTC DS1307 conectado al bus I2C1 (dirección 0x68). */
#ifndef _RTC_H_
#define _RTC_H_

#include <stdbool.h> /* Tipo bool devuelto por las funciones de inicialización, lectura y escritura */
#include <stdint.h>  /* Tipo uint8_t para cada campo de fecha y hora */

/* Estructura con los 7 campos de fecha y hora del DS1307 ya convertidos de BCD a decimal binario normal. */
typedef struct
{
	uint8_t seconds; /* Segundos en decimal (0..59) */
	uint8_t minutes; /* Minutos en decimal (0..59) */
	uint8_t hours;   /* Horas en formato 24 h (0..23) */
	uint8_t weekday; /* Día de la semana del DS1307 (1 = domingo .. 7 = sábado) */
	uint8_t day;     /* Día del mes (1..31 según mes y año) */
	uint8_t month;   /* Mes del año (1..12) */
	uint8_t year;    /* Año de dos dígitos (00..99, representando 2000..2099) */
} rtc_datetime_t;

/* Detecta el DS1307 en I2C1 y asegura que el bit CH (Clock Halt) esté en 0 para que el reloj avance */
bool rtc_init(void);

/* Indica si el DS1307 respondió correctamente durante rtc_init() */
bool rtc_is_ready(void);

/* Valida la fecha (incluye bisiestos), calcula el día de semana y escribe registros 0x03..0x06 en BCD */
bool rtc_set_date(uint8_t day, uint8_t month, uint8_t year);

/* Valida HH:MM:SS (24 h) y escribe registros 0x00..0x02 en BCD manteniendo el bit CH en 0 */
bool rtc_set_time(uint8_t hours, uint8_t minutes, uint8_t seconds);

/* Lee en una sola ráfaga I2C los 7 registros (0x00..0x06) y los entrega en decimal en *datetime */
bool rtc_get_datetime(rtc_datetime_t *datetime);

/* Utilidades de conversión entre decimal (ej. 59) y BCD empaquetado del DS1307 (ej. 0x59) */
uint8_t dec_to_bcd(uint8_t value);
uint8_t bcd_to_dec(uint8_t value);

#endif /* _RTC_H_ */
