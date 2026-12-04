/* Controla una LCD 20x4 mediante el expansor I2C PCF8574.
 * Autor: Steven Arley Oquendo Rave
 */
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
#define JOYSTICK_ADC_CENTER         2048
#define JOYSTICK_ADC_DEADZONE       400
#define LCD_GRAPH_POINT_CHAR        0U
#define LCD_GRAPH_FIRST_COLUMN      13U
#define LCD_GRAPH_WIDTH             7U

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
static bool lcd_write_row_data(uint8_t row, const uint8_t data[LCD_COLUMNS]);
static bool lcd_write_custom_char(uint8_t index, const uint8_t glyph[8]);
static int8_t lcd_scale_joystick_axis(uint16_t adc_value);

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
	char values[LCD_ROWS][LCD_COLUMNS + 1U];
	uint8_t screen[LCD_ROWS][LCD_COLUMNS];
	uint8_t point_glyph[8] = { 0U };
	int8_t x_value = lcd_scale_joystick_axis(adc_x);
	int8_t y_value = lcd_scale_joystick_axis(adc_y);
	uint8_t point_x = (uint8_t)(1U +
		(((int32_t)x_value + 10) * 22) / 20);
	uint8_t point_y = (uint8_t)(1U +
		(((int32_t)10 - y_value) * 14) / 20);
	uint8_t point_column = (uint8_t)(LCD_GRAPH_FIRST_COLUMN + 1U +
		(point_x / 5U));
	uint8_t point_row = (uint8_t)(1U + (point_y / 8U));
	uint8_t local_x = (uint8_t)(point_x % 5U);
	uint8_t local_y = (uint8_t)(point_y % 8U);
	uint8_t dot_x = (local_x == 4U) ? 3U : local_x;
	uint8_t dot_y = (local_y == 7U) ? 6U : local_y;
	uint8_t row;
	uint8_t column;

	(void)snprintf(values[0], sizeof values[0], "X:%+3d", (int)x_value);
	(void)snprintf(values[1], sizeof values[1], "Y:%+3d", (int)y_value);
	(void)snprintf(values[2], sizeof values[2], "Reposo: 0");
	(void)snprintf(values[3], sizeof values[3], "Escala: +/-10");
	memset(screen, ' ', sizeof screen);
	for (row = 0U; row < LCD_ROWS; row++) {
		memcpy(screen[row], values[row], strlen(values[row]));
	}

	for (row = 0U; row < LCD_ROWS; row++) {
		for (column = 0U; column < LCD_GRAPH_WIDTH; column++) {
			uint8_t position = (uint8_t)(LCD_GRAPH_FIRST_COLUMN + column);
			if ((column == 0U) || (column == LCD_GRAPH_WIDTH - 1U)) {
				screen[row][position] = (row == 0U || row == LCD_ROWS - 1U) ?
					'+' : '|';
			} else {
				screen[row][position] = (row == 0U || row == LCD_ROWS - 1U) ?
					'-' : ' ';
			}
	}
	}

	/* El área de dibujo es casi cuadrada, a la derecha de los valores X/Y. */
	screen[point_row][point_column] = LCD_GRAPH_POINT_CHAR;
	point_glyph[dot_y] |= (uint8_t)(1U << (4U - dot_x));
	point_glyph[dot_y + 1U] |= (uint8_t)(1U << (4U - dot_x));
	point_glyph[dot_y] |= (uint8_t)(1U << (3U - dot_x));
	point_glyph[dot_y + 1U] |= (uint8_t)(1U << (3U - dot_x));

	if (lcd_write_custom_char(LCD_GRAPH_POINT_CHAR, point_glyph)) {
		for (row = 0U; row < LCD_ROWS; row++) {
			(void)lcd_write_row_data(row, screen[row]);
		}
	}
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
	uint8_t data[LCD_COLUMNS];
	uint8_t column;

	if (!lcd_ready || (row >= LCD_ROWS) || (text == NULL)) {
		return false;
	}
	for (column = 0U; column < LCD_COLUMNS; column++) {
		data[column] = (uint8_t)((*text != '\0') ? *text++ : ' ');
	}
	return lcd_write_row_data(row, data);
}

/* Escribe 20 códigos de carácter, incluidos los códigos CGRAM que valen cero. */
static bool lcd_write_row_data(uint8_t row, const uint8_t data[LCD_COLUMNS])
{
	static const uint8_t row_address[LCD_ROWS] = { 0x00U, 0x40U, 0x14U, 0x54U };
	uint8_t data_packet[LCD_COLUMNS * 4U];
	uint8_t packet_index = 0U;
	uint8_t column;

	if (!lcd_ready || (row >= LCD_ROWS) || (data == NULL) ||
		!lcd_send_command((uint8_t)(0x80U | row_address[row]))) {
		return false;
	}
	for (column = 0U; column < LCD_COLUMNS; column++) {
		uint8_t character = data[column];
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

/* Actualiza un carácter CGRAM usando una transacción en ráfaga. */
static bool lcd_write_custom_char(uint8_t index, const uint8_t glyph[8])
{
	uint8_t data_packet[8U * 4U];
	uint8_t packet_index = 0U;
	uint8_t row;

	if ((index > 7U) || (glyph == NULL) ||
		!lcd_send_command((uint8_t)(0x40U | (index << 3U)))) {
		return false;
	}
	for (row = 0U; row < 8U; row++) {
		uint8_t value = (uint8_t)(glyph[row] & 0x1FU);
		uint8_t upper_nibble = (uint8_t)((value & 0xF0U) |
										 LCD_PIN_RS | LCD_PIN_BACKLIGHT);
		uint8_t lower_nibble = (uint8_t)((value << 4U) |
										 LCD_PIN_RS | LCD_PIN_BACKLIGHT);
		data_packet[packet_index++] = (uint8_t)(upper_nibble | LCD_PIN_ENABLE);
		data_packet[packet_index++] = upper_nibble;
		data_packet[packet_index++] = (uint8_t)(lower_nibble | LCD_PIN_ENABLE);
		data_packet[packet_index++] = lower_nibble;
	}
	return HAL_I2C_Master_Transmit(&hi2c1, lcd_i2c_address, data_packet,
								  packet_index, LCD_REFRESH_TIMEOUT) == HAL_OK;
}

/* Centro ADC=2048; ±400 cuentas de zona muerta aseguran cero en reposo. */
static int8_t lcd_scale_joystick_axis(uint16_t adc_value)
{
	int32_t offset = (int32_t)adc_value - JOYSTICK_ADC_CENTER;
	int32_t magnitude;
	int32_t range;

	if (offset > JOYSTICK_ADC_DEADZONE) {
		magnitude = offset - JOYSTICK_ADC_DEADZONE;
		range = 2047 - JOYSTICK_ADC_DEADZONE;
		return (int8_t)((magnitude * 10) / range);
	}
	if (offset < -JOYSTICK_ADC_DEADZONE) {
		magnitude = -offset - JOYSTICK_ADC_DEADZONE;
		range = 2048 - JOYSTICK_ADC_DEADZONE;
		return (int8_t)(-((magnitude * 10) / range));
	}
	return 0;
}
