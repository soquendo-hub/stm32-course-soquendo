/* Interfaz de la pantalla LCD de caracteres 20x4 (HD44780 / 2004A) con expansor I2C PCF8574. */
#ifndef _LCD_H_
#define _LCD_H_

#include <stdbool.h> /* Define bool para estado de disponibilidad y modo del servo */
#include <stdint.h>  /* Define uint16_t y uint32_t para lecturas ADC y ángulo */
#include "rtc.h"     /* Define rtc_datetime_t para dibujar la vista RTC */

/* Las tres pantallas exigidas por la rúbrica (rotables por comando UART o por pulsador PB5). */
typedef enum
{
	VIEW_RTC,      /* Vista predeterminada: muestra hora y fecha del DS1307 */
	VIEW_JOYSTICK, /* Muestra barras centradas X/Y y cuadrado continuo 2D con posición en tiempo real */
	VIEW_SERVO     /* Muestra el ángulo actual del servo y si lo controla joystick o Terminal */
} lcd_view_t;

/* Escanea la dirección I2C del PCF8574, inicializa la LCD en modo 4 bits y carga glifos CGRAM 0..6 */
bool lcd_init(void);

/* Indica si la pantalla fue detectada e inicializada correctamente */
bool lcd_is_ready(void);

/* Indica si el bus está ocupado por una transferencia asíncrona (en este driver bloqueante siempre false) */
bool lcd_is_busy(void);

/* Hook de actualización (en este driver las funciones lcd_render_* ya escriben por I2C directamente) */
bool lcd_update(void);

/* Selecciona explícitamente una vista (usado por LCD VIEW ...) */
void lcd_set_view(lcd_view_t view);

/* Devuelve la vista actualmente seleccionada */
lcd_view_t lcd_get_view(void);

/* Rota cíclicamente: VIEW_RTC -> VIEW_JOYSTICK -> VIEW_SERVO -> VIEW_RTC (usado por botón PB5) */
void lcd_next_view(void);

/* Dibuja cada una de las tres vistas en las 4 filas de la LCD */
void lcd_render_rtc(const rtc_datetime_t *datetime);
void lcd_render_joystick(uint16_t adc_x, uint16_t adc_y);
void lcd_render_servo(uint32_t angle_deg, bool manual_enabled);

/* Borra todo el contenido de la LCD enviando el comando HD44780 0x01 */
void lcd_clear(void);

#endif /* _LCD_H_ */
