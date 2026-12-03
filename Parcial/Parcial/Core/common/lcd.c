/* Controla una LCD 20x4 mediante el expansor I2C PCF8574.
 * Autor: Steven Arley Oquendo Rave
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "i2c.h"
#include "lcd.h"

#define LCD_COLUMNS                 20U
#define LCD_ROWS                    4U
#define LCD_I2C_ADDRESS_FIRST       0x20U
#define LCD_I2C_ADDRESS_LAST        0x27U
#define LCD_I2C_ALT_ADDRESS_FIRST   0x38U
#define LCD_I2C_ALT_ADDRESS_LAST    0x3FU
#define LCD_REFRESH_TIMEOUT         150U

/* Mapeo común del backpack: P0=RS, P1=RW, P2=E, P3=BL y P4..P7=D4..D7. */
#define LCD_PIN_RS                  0x01U
#define LCD_PIN_ENABLE              0x04U
#define LCD_PIN_BACKLIGHT           0x08U

static uint16_t lcd_i2c_address = 0U;
static lcd_view_t lcd_view = VIEW_RTC;
static bool lcd_ready = false;

static bool lcd_write_expander(uint8_t value);
static bool lcd_write_nibble(uint8_t nibble, bool register_select);
static bool lcd_send_byte(uint8_t value, bool register_select);
static bool lcd_send_command(uint8_t command);
static bool lcd_write_line(uint8_t row, const char *text);

/* Busca el backpack en las direcciones usuales e inicializa la interfaz 4-bit. */
bool lcd_init(void)
{
	uint8_t address;
	bool found = false;

	lcd_ready = false;
	for (address = LCD_I2C_ADDRESS_FIRST;
		 address <= LCD_I2C_ADDRESS_LAST; address++) {
		if (HAL_I2C_IsDeviceReady(&hi2c1, (uint16_t)(address << 1U), 2U,
								  LCD_REFRESH_TIMEOUT) == HAL_OK) {
			lcd_i2c_address = (uint16_t)(address << 1U);
			found = true;
			break;
		}
	}
	if (!found) {
		for (address = LCD_I2C_ALT_ADDRESS_FIRST;
			 address <= LCD_I2C_ALT_ADDRESS_LAST; address++) {
			if (HAL_I2C_IsDeviceReady(&hi2c1, (uint16_t)(address << 1U), 2U,
									  LCD_REFRESH_TIMEOUT) == HAL_OK) {
				lcd_i2c_address = (uint16_t)(address << 1U);
				found = true;
				break;
			}
		}
	}
	if (!found) {
		return false;
	}

	HAL_Delay(50U);
	if (!lcd_write_nibble(0x03U, false)) {
		return false;
	}
	HAL_Delay(5U);
	if (!lcd_write_nibble(0x03U, false)) {
		return false;
	}
	HAL_Delay(1U);
	if (!lcd_write_nibble(0x03U, false) ||
		!lcd_write_nibble(0x02U, false) ||
		!lcd_send_command(0x28U) ||	/* 4 bits, 2 display lines, matriz 5x8. */
		!lcd_send_command(0x0CU) ||	/* Pantalla encendida, cursor apagado. */
		!lcd_send_command(0x06U) ||	/* Avanzar cursor después de cada carácter. */
		!lcd_send_command(0x01U)) {
		return false;
	}
	HAL_Delay(2U);
	lcd_ready = true;
	lcd_view = VIEW_RTC;
	if (!lcd_write_line(0U, "LCD 2004A PCF8574") ||
		!lcd_write_line(1U, "I2C detectado") ||
		!lcd_write_line(2U, "PB8=SCL PB9=SDA") ||
		!lcd_write_line(3U, "Inicializacion OK")) {
		lcd_ready = false;
		return false;
	}
	return true;
}

bool lcd_is_ready(void)
{
	return lcd_ready;
}

/* Las escrituras son bloqueantes y se ejecutan desde app_loop, fuera de IRQ. */
bool lcd_is_busy(void)
{
	return false;
}

bool lcd_update(void)
{
	return lcd_ready;
}

void lcd_set_view(lcd_view_t view)
{
	if ((uint32_t)view <= (uint32_t)VIEW_SERVO) {
		lcd_view = view;
	}
}

lcd_view_t lcd_get_view(void)
{
	return lcd_view;
}

void lcd_next_view(void)
{
	lcd_view = (lcd_view_t)(((uint32_t)lcd_view + 1U) % 3U);
}

void lcd_render_rtc(const rtc_datetime_t *datetime)
{
	char time_text[LCD_COLUMNS + 1U];
	char date_text[LCD_COLUMNS + 1U];

	if (datetime == NULL) {
		(void)lcd_write_line(0U, "RELOJ / RTC");
		(void)lcd_write_line(1U, "RTC no disponible");
		(void)lcd_write_line(2U, "Revise modulo I2C");
		(void)lcd_write_line(3U, "LCD: PCF8574 OK");
		return;
	}
	(void)snprintf(time_text, sizeof time_text, "Hora %02u:%02u:%02u",
				   (unsigned int)(datetime->hours % 100U),
				   (unsigned int)(datetime->minutes % 100U),
				   (unsigned int)(datetime->seconds % 100U));
	(void)snprintf(date_text, sizeof date_text, "Fecha %02u/%02u/20%02u",
				   (unsigned int)(datetime->day % 100U),
				   (unsigned int)(datetime->month % 100U),
				   (unsigned int)(datetime->year % 100U));
	(void)lcd_write_line(0U, "RELOJ / RTC");
	(void)lcd_write_line(1U, time_text);
	(void)lcd_write_line(2U, date_text);
	(void)lcd_write_line(3U, "SW: cambiar vista");
}

void lcd_render_joystick(uint16_t adc_x, uint16_t adc_y)
{
	char line[LCD_COLUMNS + 1U];
	uint32_t x_percent = ((uint32_t)adc_x * 100U) / 4095U;
	uint32_t y_percent = ((uint32_t)adc_y * 100U) / 4095U;
	int angle_deg = (int)(atan2f((float)((int32_t)adc_y - 2048),
								 (float)((int32_t)adc_x - 2048)) *
								 (180.0f / 3.14159265f));

	if (angle_deg < 0) {
		angle_deg += 360;
	}
	(void)lcd_write_line(0U, "JOYSTICK");
	(void)snprintf(line, sizeof line, "X: %4u (%3lu%%)",
				   (unsigned int)adc_x, (unsigned long)x_percent);
	(void)lcd_write_line(1U, line);
	(void)snprintf(line, sizeof line, "Y: %4u (%3lu%%)",
				   (unsigned int)adc_y, (unsigned long)y_percent);
	(void)lcd_write_line(2U, line);
	(void)snprintf(line, sizeof line, "Angulo: %3d grados", angle_deg);
	(void)lcd_write_line(3U, line);
}

void lcd_render_servo(uint32_t angle_deg, bool manual_enabled)
{
	char line[LCD_COLUMNS + 1U];

	if (angle_deg > 180U) {
		angle_deg = 180U;
	}
	(void)lcd_write_line(0U, "CONTROL DE SERVO");
	(void)snprintf(line, sizeof line, "Angulo: %3lu grados",
				   (unsigned long)angle_deg);
	(void)lcd_write_line(1U, line);
	(void)lcd_write_line(2U, manual_enabled ? "Control: joystick" :
											 "Control: manual");
	(void)lcd_write_line(3U, "SW: cambiar vista");
}

void lcd_clear(void)
{
	if (lcd_ready) {
		(void)lcd_send_command(0x01U);
	}
}

static bool lcd_write_expander(uint8_t value)
{
	return HAL_I2C_Master_Transmit(&hi2c1, lcd_i2c_address, &value, 1U,
								  LCD_REFRESH_TIMEOUT) == HAL_OK;
}

static bool lcd_write_nibble(uint8_t nibble, bool register_select)
{
	uint8_t value = (uint8_t)((nibble << 4U) | LCD_PIN_BACKLIGHT);
	if (register_select) {
		value |= LCD_PIN_RS;
	}
	return lcd_write_expander((uint8_t)(value | LCD_PIN_ENABLE)) &&
		   lcd_write_expander(value);
}

static bool lcd_send_byte(uint8_t value, bool register_select)
{
	return lcd_write_nibble((uint8_t)(value >> 4U), register_select) &&
		   lcd_write_nibble((uint8_t)(value & 0x0FU), register_select);
}

static bool lcd_send_command(uint8_t command)
{
	if (!lcd_send_byte(command, false)) {
		return false;
	}
	if ((command == 0x01U) || (command == 0x02U)) {
		HAL_Delay(2U);
	}
	return true;
}

static bool lcd_write_line(uint8_t row, const char *text)
{
	static const uint8_t row_address[LCD_ROWS] = { 0x00U, 0x40U, 0x14U, 0x54U };
	uint8_t data_packet[LCD_COLUMNS * 4U];
	uint8_t column;
	uint8_t packet_index = 0U;
	uint8_t address;

	if (!lcd_ready || (row >= LCD_ROWS) || (text == NULL)) {
		return false;
	}
	address = (uint8_t)(0x80U | row_address[row]);
	if (!lcd_send_command(address)) {
		return false;
	}
	for (column = 0U; column < LCD_COLUMNS; column++) {
		uint8_t character = (uint8_t)((*text != '\0') ? *text++ : ' ');
		uint8_t upper_nibble = (uint8_t)((character & 0xF0U) |
										 LCD_PIN_RS | LCD_PIN_BACKLIGHT);
		uint8_t lower_nibble = (uint8_t)((character << 4U) |
										 LCD_PIN_RS | LCD_PIN_BACKLIGHT);
		data_packet[packet_index++] = (uint8_t)(upper_nibble | LCD_PIN_ENABLE);
		data_packet[packet_index++] = upper_nibble;
		data_packet[packet_index++] = (uint8_t)(lower_nibble | LCD_PIN_ENABLE);
		data_packet[packet_index++] = lower_nibble;
	}
	return HAL_I2C_Master_Transmit(&hi2c1, lcd_i2c_address, data_packet,
								  packet_index, LCD_REFRESH_TIMEOUT) == HAL_OK;
}
