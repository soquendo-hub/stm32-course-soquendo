/* Interfaz de OLED I2C 128x64, framebuffer y vistas del parcial. */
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
void lcd_draw_pixel(int16_t x, int16_t y, bool on);
void lcd_draw_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1);
void lcd_draw_rect(int16_t x, int16_t y, int16_t width, int16_t height,
			   bool filled);
void lcd_draw_circle(int16_t center_x, int16_t center_y, int16_t radius,
				 bool filled);
void lcd_draw_text(int16_t x, int16_t y, const char *text, uint8_t scale);

#endif /* _LCD_H_ */
