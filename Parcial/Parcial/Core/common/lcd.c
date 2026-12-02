/* Dibuja tres vistas en OLED 128x64 SSD1306 por el bus I2C1 compartido.
 * Autor: Steven Arley Oquendo Rave
 */
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "i2c.h"
#include "lcd.h"

#define LCD_WIDTH             128U
#define LCD_HEIGHT            64U
#define LCD_BUFFER_SIZE       1024U
#define LCD_I2C_ADDRESS_3C    (0x3CU << 1U)
#define LCD_I2C_ADDRESS_3D    (0x3DU << 1U)
#define LCD_CONTROL_COMMAND   0x00U
#define LCD_CONTROL_DATA      0x40U
#define LCD_REFRESH_TIMEOUT   150U
#define LCD_PI                3.14159265f

/* SSD1306 usa ocho páginas de ocho píxeles; cada byte representa una columna. */
static uint8_t lcd_buffer[LCD_BUFFER_SIZE];
static uint8_t lcd_data_packet[LCD_BUFFER_SIZE + 1U];
static uint16_t lcd_i2c_address = LCD_I2C_ADDRESS_3C;
static lcd_view_t lcd_view = VIEW_RTC;
static bool lcd_ready = false;
static volatile bool lcd_transfer_busy = false;

/* Fuente 5x7: primero dígitos, luego A-Z y al final espacio, :, /, -, .. */
static const uint8_t font_5x7[40][5] =
{
	{ 0x3E, 0x51, 0x49, 0x45, 0x3E }, { 0x00, 0x42, 0x7F, 0x40, 0x00 },
	{ 0x42, 0x61, 0x51, 0x49, 0x46 }, { 0x21, 0x41, 0x45, 0x4B, 0x31 },
	{ 0x18, 0x14, 0x12, 0x7F, 0x10 }, { 0x27, 0x45, 0x45, 0x45, 0x39 },
	{ 0x3C, 0x4A, 0x49, 0x49, 0x30 }, { 0x01, 0x71, 0x09, 0x05, 0x03 },
	{ 0x36, 0x49, 0x49, 0x49, 0x36 }, { 0x06, 0x49, 0x49, 0x29, 0x1E },
	{ 0x7E, 0x11, 0x11, 0x11, 0x7E }, { 0x7F, 0x49, 0x49, 0x49, 0x36 },
	{ 0x3E, 0x41, 0x41, 0x41, 0x22 }, { 0x7F, 0x41, 0x41, 0x22, 0x1C },
	{ 0x7F, 0x49, 0x49, 0x49, 0x41 }, { 0x7F, 0x09, 0x09, 0x09, 0x01 },
	{ 0x3E, 0x41, 0x49, 0x49, 0x7A }, { 0x7F, 0x08, 0x08, 0x08, 0x7F },
	{ 0x00, 0x41, 0x7F, 0x41, 0x00 }, { 0x20, 0x40, 0x41, 0x3F, 0x01 },
	{ 0x7F, 0x08, 0x14, 0x22, 0x41 }, { 0x7F, 0x40, 0x40, 0x40, 0x40 },
	{ 0x7F, 0x02, 0x0C, 0x02, 0x7F }, { 0x7F, 0x04, 0x08, 0x10, 0x7F },
	{ 0x3E, 0x41, 0x41, 0x41, 0x3E }, { 0x7F, 0x09, 0x09, 0x09, 0x06 },
	{ 0x3E, 0x41, 0x51, 0x21, 0x5E }, { 0x7F, 0x09, 0x19, 0x29, 0x46 },
	{ 0x46, 0x49, 0x49, 0x49, 0x31 }, { 0x01, 0x01, 0x7F, 0x01, 0x01 },
	{ 0x3F, 0x40, 0x40, 0x40, 0x3F }, { 0x1F, 0x20, 0x40, 0x20, 0x1F },
	{ 0x3F, 0x40, 0x38, 0x40, 0x3F }, { 0x63, 0x14, 0x08, 0x14, 0x63 },
	{ 0x07, 0x08, 0x70, 0x08, 0x07 }, { 0x61, 0x51, 0x49, 0x45, 0x43 },
	{ 0x00, 0x00, 0x00, 0x00, 0x00 }, { 0x00, 0x36, 0x36, 0x00, 0x00 },
	{ 0x20, 0x10, 0x08, 0x04, 0x02 }, { 0x08, 0x08, 0x08, 0x08, 0x08 }
};

static void font_get_glyph(char character, uint8_t glyph[5]);
static bool lcd_send_commands(const uint8_t *commands, uint16_t length);

/* Detecta el OLED en 0x3C y lo inicializa; el bus ya debe estar listo. */
bool lcd_init(void)
{
	static const uint8_t init_sequence[] =
	{
		LCD_CONTROL_COMMAND, 0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00,
		0x40, 0x8D, 0x14, 0x20, 0x00, 0xA1, 0xC8, 0xDA, 0x12, 0x81,
		0x7F, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF
	};

	lcd_ready = false;
	if (HAL_I2C_IsDeviceReady(&hi2c1, LCD_I2C_ADDRESS_3C, 2U,
							  LCD_REFRESH_TIMEOUT) == HAL_OK) {
		lcd_i2c_address = LCD_I2C_ADDRESS_3C;
	} else if (HAL_I2C_IsDeviceReady(&hi2c1, LCD_I2C_ADDRESS_3D, 2U,
									 LCD_REFRESH_TIMEOUT) == HAL_OK) {
		lcd_i2c_address = LCD_I2C_ADDRESS_3D;
	} else {
		return false;
	}

	if (HAL_I2C_Master_Transmit(&hi2c1, lcd_i2c_address,
								(uint8_t *)init_sequence,
								(uint16_t)sizeof init_sequence,
								LCD_REFRESH_TIMEOUT) != HAL_OK) {
		return false;
	}

	memset(lcd_buffer, 0, sizeof lcd_buffer);
	lcd_view = VIEW_RTC;
	lcd_ready = true;
	return true;
}

/* Indica si el OLED respondió e inicializó correctamente. */
bool lcd_is_ready(void)
{
	return lcd_ready;
}

/* Indica si una transferencia I2C de framebuffer sigue activa por interrupción. */
bool lcd_is_busy(void)
{
	return lcd_transfer_busy;
}

/*
 * Envía el área completa del framebuffer en una sola transacción de datos.
 * Se usa direccionamiento horizontal, columnas 0..127 y páginas 0..7.
 */
bool lcd_update(void)
{
	static const uint8_t set_window[] =
		{ LCD_CONTROL_COMMAND, 0x21, 0x00, 0x7F, 0x22, 0x00, 0x07 };

	if (!lcd_ready || lcd_transfer_busy) {
		return false;
	}

	if (!lcd_send_commands(&set_window[1],
						  (uint16_t)(sizeof set_window - 1U))) {
		return false;
	}

	/* Enviar control byte 0x40 seguido por los 1024 bytes de imagen. */
	lcd_data_packet[0] = LCD_CONTROL_DATA;
	memcpy(&lcd_data_packet[1], lcd_buffer, sizeof lcd_buffer);
	lcd_transfer_busy = true;
	if (HAL_I2C_Master_Transmit_IT(&hi2c1, lcd_i2c_address,
								   lcd_data_packet,
								   (uint16_t)sizeof lcd_data_packet) != HAL_OK) {
		lcd_transfer_busy = false;
		return false;
	}
	return true;
}

/* HAL termina la transferencia larga sin detener app_loop(). */
void HAL_I2C_MasterTxCpltCallback(I2C_HandleTypeDef *hi2c)
{
	if ((hi2c->Instance == I2C1) && lcd_transfer_busy) {
		lcd_transfer_busy = false;
	}
}

/* Libera el módulo si una transferencia LCD terminó con error de bus. */
void HAL_I2C_ErrorCallback(I2C_HandleTypeDef *hi2c)
{
	if ((hi2c->Instance == I2C1) && lcd_transfer_busy) {
		lcd_transfer_busy = false;
	}
}

/* Cambia la vista lógica; el dibujo y la transferencia ocurren en app_loop(). */
void lcd_set_view(lcd_view_t view)
{
	if ((uint32_t)view <= (uint32_t)VIEW_SERVO) {
		lcd_view = view;
	}
}

/* Devuelve la vista seleccionada actualmente. */
lcd_view_t lcd_get_view(void)
{
	return lcd_view;
}

/* Rota RTC -> joystick -> servo -> RTC, sin ejecutar I2C desde EXTI. */
void lcd_next_view(void)
{
	lcd_view = (lcd_view_t)(((uint32_t)lcd_view + 1U) % 3U);
}

/* Dibuja hora grande y fecha debajo; los datos ya vienen convertidos por rtc.c. */
void lcd_render_rtc(const rtc_datetime_t *datetime)
{
	char time_text[9];
	char date_text[9];

	lcd_clear();
	lcd_draw_text(48, 2, "RTC", 1U);
	if (datetime == NULL) {
		lcd_draw_text(34, 28, "RTC ERROR", 1U);
		return;
	}

	(void)snprintf(time_text, sizeof time_text, "%02u:%02u:%02u",
				   (unsigned int)(datetime->hours % 100U),
				   (unsigned int)(datetime->minutes % 100U),
				   (unsigned int)(datetime->seconds % 100U));
	(void)snprintf(date_text, sizeof date_text, "%02u/%02u/%02u",
				   (unsigned int)(datetime->day % 100U),
				   (unsigned int)(datetime->month % 100U),
				   (unsigned int)(datetime->year % 100U));
	lcd_draw_text(16, 20, time_text, 2U);
	lcd_draw_text(40, 48, date_text, 1U);
}

/* Dibuja joystick en el cuadro y presenta valores 0..10 y ángulo polar. */
void lcd_render_joystick(uint16_t adc_x, uint16_t adc_y)
{
	char text[16];
	uint32_t x_10 = ((uint32_t)adc_x * 10U) / 4095U;
	uint32_t y_10 = ((uint32_t)adc_y * 10U) / 4095U;
	int32_t dx = (int32_t)adc_x - 2048;
	int32_t dy = (int32_t)adc_y - 2048;
	int angle_deg = (int)(atan2f((float)dy, (float)dx) *
						   (180.0f / LCD_PI));
	int16_t left = 5;
	int16_t top = 13;
	int16_t width = 48;
	int16_t height = 48;
	int16_t point_x = (int16_t)(left + 3 +
		((uint32_t)adc_x * (uint32_t)(width - 7)) / 4095U);
	int16_t point_y = (int16_t)(top + height - 4 -
		((uint32_t)adc_y * (uint32_t)(height - 7)) / 4095U);

	if (angle_deg < 0) {
		angle_deg += 360;
	}
	lcd_clear();
	lcd_draw_text(34, 1, "JOYSTICK", 1U);
	lcd_draw_rect(left, top, width, height, false);
	lcd_draw_line((int16_t)(left + width / 2), (int16_t)(top + 2),
			   (int16_t)(left + width / 2), (int16_t)(top + height - 3));
	lcd_draw_line((int16_t)(left + 2), (int16_t)(top + height / 2),
			   (int16_t)(left + width - 3), (int16_t)(top + height / 2));
	lcd_draw_circle(point_x, point_y, 2, true);

	(void)snprintf(text, sizeof text, "X %lu/10", (unsigned long)x_10);
	lcd_draw_text(61, 19, text, 1U);
	(void)snprintf(text, sizeof text, "Y %lu/10", (unsigned long)y_10);
	lcd_draw_text(61, 31, text, 1U);
	(void)snprintf(text, sizeof text, "PHI %03d", angle_deg);
	lcd_draw_text(61, 45, text, 1U);
}

/* Dibuja base y brazo del servo; el estado manual se muestra al lado. */
void lcd_render_servo(uint32_t angle_deg, bool manual_enabled)
{
	char text[16];
	float angle_rad;
	int16_t pivot_x = 31;
	int16_t pivot_y = 56;
	int16_t endpoint_x;
	int16_t endpoint_y;

	if (angle_deg > 180U) {
		angle_deg = 180U;
	}
	angle_rad = ((float)angle_deg * LCD_PI) / 180.0f;
	endpoint_x = (int16_t)(pivot_x + (int16_t)(29.0f * cosf(angle_rad)));
	endpoint_y = (int16_t)(pivot_y - (int16_t)(29.0f * sinf(angle_rad)));

	lcd_clear();
	lcd_draw_text(41, 1, "SERVO", 1U);
	lcd_draw_line(5, pivot_y, 59, pivot_y);
	lcd_draw_circle(pivot_x, pivot_y, 3, true);
	for (int16_t degrees = 0; degrees <= 180; degrees += 5) {
		float radians = ((float)degrees * LCD_PI) / 180.0f;
		int16_t arc_x = (int16_t)(pivot_x + (int16_t)(34.0f * cosf(radians)));
		int16_t arc_y = (int16_t)(pivot_y - (int16_t)(34.0f * sinf(radians)));
		lcd_draw_pixel(arc_x, arc_y, true);
	}
	lcd_draw_line(pivot_x, pivot_y, endpoint_x, endpoint_y);

	lcd_draw_text(68, 19, "ANGLE", 1U);
	(void)snprintf(text, sizeof text, "%03lu DEG", (unsigned long)angle_deg);
	lcd_draw_text(68, 31, text, 1U);
	lcd_draw_text(68, 45, "JOY", 1U);
	lcd_draw_text(92, 45, manual_enabled ? "ON" : "OFF", 1U);
}

/* Pone a cero los 1024 bytes que representan los 128x64 píxeles. */
void lcd_clear(void)
{
	memset(lcd_buffer, 0, sizeof lcd_buffer);
}

/* Escribe un píxel en formato SSD1306 vertical-page dentro de los límites. */
void lcd_draw_pixel(int16_t x, int16_t y, bool on)
{
	uint16_t index;
	uint8_t bit_mask;

	if ((x < 0) || (x >= (int16_t)LCD_WIDTH) ||
		(y < 0) || (y >= (int16_t)LCD_HEIGHT)) {
		return;
	}

	index = (uint16_t)(((uint16_t)y / 8U) * LCD_WIDTH + (uint16_t)x);
	bit_mask = (uint8_t)(1U << ((uint16_t)y % 8U));
	if (on) {
		lcd_buffer[index] |= bit_mask;
	} else {
		lcd_buffer[index] &= (uint8_t)~bit_mask;
	}
}

/* Traza una línea recta con el algoritmo entero de Bresenham. */
void lcd_draw_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
	int32_t dx = abs((int32_t)x1 - x0);
	int32_t sx = (x0 < x1) ? 1 : -1;
	int32_t dy = -abs((int32_t)y1 - y0);
	int32_t sy = (y0 < y1) ? 1 : -1;
	int32_t error = dx + dy;

	while (true) {
		int32_t doubled_error;
		lcd_draw_pixel(x0, y0, true);
		if ((x0 == x1) && (y0 == y1)) {
			break;
		}
		doubled_error = 2 * error;
		if (doubled_error >= dy) {
			error += dy;
			x0 = (int16_t)(x0 + sx);
		}
		if (doubled_error <= dx) {
			error += dx;
			y0 = (int16_t)(y0 + sy);
		}
	}
}

/* Dibuja rectángulo lleno o solo su contorno. */
void lcd_draw_rect(int16_t x, int16_t y, int16_t width, int16_t height,
			   bool filled)
{
	if ((width <= 0) || (height <= 0)) {
		return;
	}
	if (filled) {
		for (int16_t row = 0; row < height; row++) {
			lcd_draw_line(x, (int16_t)(y + row),
						  (int16_t)(x + width - 1), (int16_t)(y + row));
		}
	} else {
		lcd_draw_line(x, y, (int16_t)(x + width - 1), y);
		lcd_draw_line(x, y, x, (int16_t)(y + height - 1));
		lcd_draw_line((int16_t)(x + width - 1), y,
					  (int16_t)(x + width - 1), (int16_t)(y + height - 1));
		lcd_draw_line(x, (int16_t)(y + height - 1),
					  (int16_t)(x + width - 1), (int16_t)(y + height - 1));
	}
}

/* Dibuja círculo relleno o anillo usando distancia cuadrada, sin sqrt(). */
void lcd_draw_circle(int16_t center_x, int16_t center_y, int16_t radius,
				 bool filled)
{
	int32_t radius_squared;
	int32_t inner_squared;

	if (radius < 0) {
		return;
	}
	radius_squared = (int32_t)radius * radius;
	inner_squared = (radius > 0) ? ((int32_t)(radius - 1) * (radius - 1)) : -1;
	for (int16_t y = (int16_t)-radius; y <= radius; y++) {
		for (int16_t x = (int16_t)-radius; x <= radius; x++) {
			int32_t distance_squared = ((int32_t)x * x) + ((int32_t)y * y);
			if ((distance_squared <= radius_squared) &&
				(filled || (distance_squared >= inner_squared))) {
				lcd_draw_pixel((int16_t)(center_x + x),
							   (int16_t)(center_y + y), true);
			}
		}
	}
}

/* Dibuja texto ASCII en fuente 5x7; scale=2 produce caracteres 10x14. */
void lcd_draw_text(int16_t x, int16_t y, const char *text, uint8_t scale)
{
	if ((text == NULL) || (scale == 0U)) {
		return;
	}

	while (*text != '\0') {
		uint8_t glyph[5];
		font_get_glyph(*text, glyph);
		for (uint8_t column = 0U; column < 5U; column++) {
			for (uint8_t row = 0U; row < 7U; row++) {
				if ((glyph[column] & (1U << row)) != 0U) {
					for (uint8_t sx = 0U; sx < scale; sx++) {
						for (uint8_t sy = 0U; sy < scale; sy++) {
							lcd_draw_pixel(
								(int16_t)(x + (column * scale) + sx),
								(int16_t)(y + (row * scale) + sy), true);
						}
					}
				}
			}
		}
		x = (int16_t)(x + (6U * scale));
		text++;
	}
}

/* Mapea dígitos, letras mayúsculas y signos usados por las tres vistas. */
static void font_get_glyph(char character, uint8_t glyph[5])
{
	uint8_t index = 36U;

	if ((character >= '0') && (character <= '9')) {
		index = (uint8_t)(character - '0');
	} else if ((character >= 'A') && (character <= 'Z')) {
		index = (uint8_t)(10 + character - 'A');
	} else if (character == ':') {
		index = 37U;
	} else if (character == '/') {
		index = 38U;
	} else if (character == '-') {
		index = 39U;
	}
	memcpy(glyph, font_5x7[index], 5U);
}

/* Envía una secuencia de comandos precedida por el control byte 0x00. */
static bool lcd_send_commands(const uint8_t *commands, uint16_t length)
{
	uint8_t packet[8];

	if ((commands == NULL) || (length > (sizeof packet - 1U))) {
		return false;
	}
	packet[0] = LCD_CONTROL_COMMAND;
	memcpy(&packet[1], commands, length);
	return HAL_I2C_Master_Transmit(&hi2c1, lcd_i2c_address, packet,
								   (uint16_t)(length + 1U),
								   LCD_REFRESH_TIMEOUT) == HAL_OK;
}
