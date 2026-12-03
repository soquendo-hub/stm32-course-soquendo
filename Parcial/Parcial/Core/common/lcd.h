/* Interfaz de LCD de caracteres 20x4 con expansor I2C PCF8574. */
#ifndef _LCD_H_
#define _LCD_H_

#include <stdbool.h>
#include <stdint.h>
#include "rtc.h"

typedef enum
{
	VIEW_RTC,
	VIEW_JOYSTICK,
	VIEW_SERVO
} lcd_view_t;

bool lcd_init(void);
bool lcd_is_ready(void);
bool lcd_is_busy(void);
bool lcd_update(void);
void lcd_set_view(lcd_view_t view);
lcd_view_t lcd_get_view(void);
void lcd_next_view(void);

void lcd_render_rtc(const rtc_datetime_t *datetime);
void lcd_render_joystick(uint16_t adc_x, uint16_t adc_y);
void lcd_render_servo(uint32_t angle_deg, bool manual_enabled);

void lcd_clear(void);

#endif /* _LCD_H_ */
