/* Controla una pantalla LCD 20x4 (2004A / HD44780) mediante el expansor I2C PCF8574 en I2C1.
 * Autor: Steven Arley Oquendo Rave
 */
#include <stdio.h>                     /* Provee snprintf() para formatear hora, fecha y ángulo con enteros */
#include <string.h>                    /* Provee memset() y memcpy() para armar la matriz de 4x20 caracteres */
#include "i2c.h"                       /* Provee extern hi2c1 (bus I2C1 en PB8/PB9 a 100 kHz) */
#include "lcd.h"                       /* Tipo lcd_view_t y prototipos públicos */

#define LCD_COLUMNS                 20U   /* Ancho de la LCD 2004A: 20 columnas por fila */
#define LCD_ROWS                    4U    /* Alto de la LCD 2004A: 4 filas */
#define LCD_I2C_ADDRESS_FIRST       0x20U /* Rango estándar de direcciones de 7 bits del PCF8574 (0x20..0x27) */
#define LCD_I2C_ADDRESS_LAST        0x27U
#define LCD_I2C_ALT_ADDRESS_FIRST   0x38U /* Rango alternativo del PCF8574A (0x38..0x3F) */
#define LCD_I2C_ALT_ADDRESS_LAST    0x3FU
#define LCD_REFRESH_TIMEOUT         150U  /* Timeout máximo en ms por cada transferencia I2C */
#define JOYSTICK_ADC_CENTER         2048  /* Punto medio ideal del ADC de 12 bits (4096 / 2) */
#define JOYSTICK_ADC_DEADZONE       400   /* Zona muerta de +-400 cuentas para que el reposo sea estable */
#define LCD_CHAR_TOP_LEFT           0U    /* Código CGRAM 0: esquina superior izquierda del cuadro continuo */
#define LCD_CHAR_TOP_EDGE           1U    /* Código CGRAM 1: borde superior (línea en y=0) */
#define LCD_CHAR_TOP_RIGHT          2U    /* Código CGRAM 2: esquina superior derecha */
#define LCD_CHAR_VERT_EDGE          3U    /* Código CGRAM 3: borde vertical (compartido por lado izq y der en x=2) */
#define LCD_CHAR_BOT_LEFT           4U    /* Código CGRAM 4: esquina inferior izquierda */
#define LCD_CHAR_BOT_EDGE           5U    /* Código CGRAM 5: borde inferior (línea en y=7) */
#define LCD_CHAR_BOT_RIGHT          6U    /* Código CGRAM 6: esquina inferior derecha */
#define LCD_CHAR_POINT              7U    /* Código CGRAM 7: celda dinámica que combina el borde (si hay) + punto 2x2 */
#define LCD_GRAPH_FIRST_COLUMN      13U   /* Columna donde inicia el cuadrado en la mitad derecha (cols 13..19) */
#define LCD_GRAPH_WIDTH             7U    /* 7 columnas x 4 filas -> marco físico ~21,3 x 20,8 mm (cuadrado 1:1) */
#define LCD_GRAPH_MAX_POS_X         21U   /* 22 posiciones horizontales válidas del punto 2x2 (0..21) */
#define LCD_GRAPH_MAX_POS_Y         25U   /* 26 posiciones verticales válidas del punto 2x2 (0..25) */
#define LCD_BAR_HALF_STEPS          4U    /* 4 bloques a cada lado del centro '|' en las barras X e Y */
#define LCD_BAR_CENTER_COL          5U    /* Columna 5 es la marca central '|' de "[----|----]" (cols 0..10) */
#define LCD_CHAR_FULL_BLOCK         0xFFU /* Carácter ROM HD44780 de bloque sólido 5x8 usado para rellenar barras */

/* Mapeo hardware de los 8 bits del expansor PCF8574 hacia el controlador HD44780:
 * P0=RS (0=comando, 1=dato), P1=RW (siempre 0=escritura), P2=E (pulso latch), P3=Backlight, P4..P7=D4..D7. */
#define LCD_PIN_RS                  0x01U /* Bit 0: selecciona registro de datos (1) o comando (0) */
#define LCD_PIN_ENABLE              0x04U /* Bit 2: flanco de bajada en E captura el nibble D4..D7 en la LCD */
#define LCD_PIN_BACKLIGHT           0x08U /* Bit 3: mantiene encendida la luz de fondo de la pantalla */

static uint16_t lcd_i2c_address = 0U;     /* Dirección I2C detectada (ya desplazada << 1 para HAL) */
static lcd_view_t lcd_view = VIEW_RTC;    /* Vista activa actual (inicia en RTC por defecto) */
static bool lcd_ready = false;            /* true si se detectó e inicializó el PCF8574 + HD44780 */
static bool lcd_box_chars_loaded = false; /* true una vez cargados los 7 glifos fijos de borde en CGRAM 0..6 */

/* 7 glifos CGRAM (0..6, matriz 5x8, bit4=izq .. bit0=der) para trazar un cuadro continuo de 4 filas con borde de 1 px. */
static const uint8_t lcd_box_glyphs[7][8] = {
	{ 0x07U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U }, /* 0: esquina sup-izq (y=0 en x=2..4, x=2 en y=0..7) */
	{ 0x1FU, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U }, /* 1: borde superior  (y=0 completo) */
	{ 0x1CU, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U }, /* 2: esquina sup-der (y=0 en x=0..2, x=2 en y=0..7) */
	{ 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U }, /* 3: borde vertical  (x=2 en todas las filas) */
	{ 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x07U }, /* 4: esquina inf-izq (y=7 en x=2..4, x=2 en y=0..7) */
	{ 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x1FU }, /* 5: borde inferior  (y=7 completo) */
	{ 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x1CU }  /* 6: esquina inf-der (y=7 en x=0..2, x=2 en y=0..7) */
};

/* Prototipos privados de bajo nivel I2C/HD44780 y de geometría de la vista Joystick */
static bool lcd_write_expander(uint8_t value);
static bool lcd_write_nibble(uint8_t nibble, bool register_select);
static bool lcd_send_byte(uint8_t value, bool register_select);
static bool lcd_send_command(uint8_t command);
static bool lcd_write_line(uint8_t row, const char *text);
static bool lcd_write_row_data(uint8_t row, const uint8_t data[LCD_COLUMNS]);
static bool lcd_write_custom_char(uint8_t index, const uint8_t glyph[8]);
static bool lcd_load_box_chars(void);
static int8_t lcd_scale_joystick_bar(uint16_t adc_value);
static uint8_t lcd_map_joystick_pos(uint16_t adc_value, uint8_t max_pos,
									bool invert);
static void lcd_draw_centered_bar(uint8_t row_buf[LCD_COLUMNS], int8_t level);

/*
 * Autodetecta el expansor PCF8574 en I2C1 (0x20..0x27 o 0x38..0x3F), ejecuta la secuencia
 * oficial del datasheet HD44780 para entrar a interfaz de 4 bits, carga los glifos del cuadro
 * y muestra un mensaje inicial de confirmación.
 */
bool lcd_init(void)
{
	uint8_t address;
	bool found = false;

	lcd_ready = false;
	/* 1. Escaneo del rango PCF8574 (0x20..0x27, usualmente 0x27) */
	for (address = LCD_I2C_ADDRESS_FIRST;
		 address <= LCD_I2C_ADDRESS_LAST; address++) {
		if (HAL_I2C_IsDeviceReady(&hi2c1, (uint16_t)(address << 1U), 2U,
								  LCD_REFRESH_TIMEOUT) == HAL_OK) {
			lcd_i2c_address = (uint16_t)(address << 1U);
			found = true;
			break;
		}
	}
	/* 2. Si no apareció, escanea el rango alternativo PCF8574A (0x38..0x3F) */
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
		return false; /* LCD ausente: el resto del parcial sigue funcionando */
	}

	/* 3. Secuencia estándar de arranque HD44780 por nibbles (0x03 x3 -> 0x02 para modo 4 bits) */
	HAL_Delay(50U);                                   /* Espera de estabilización tras encendido (>40 ms) */
	if (!lcd_write_nibble(0x03U, false)) {
		return false;
	}
	HAL_Delay(5U);                                    /* Pausa mínima >4,1 ms */
	if (!lcd_write_nibble(0x03U, false)) {
		return false;
	}
	HAL_Delay(1U);                                    /* Pausa mínima >100 us */
	if (!lcd_write_nibble(0x03U, false) ||            /* Tercer pulso 0x03 de sincronización */
		!lcd_write_nibble(0x02U, false) ||            /* Cambia el bus del HD44780 a modo 4 bits */
		!lcd_send_command(0x28U) ||                   /* Function Set: 4 bits, multilínea, matriz 5x8 */
		!lcd_send_command(0x0CU) ||                   /* Display Control: pantalla ON, cursor OFF, parpadeo OFF */
		!lcd_send_command(0x06U) ||                   /* Entry Mode: auto-incrementar cursor a la derecha */
		!lcd_send_command(0x01U)) {                   /* Clear Display: borra DDRAM y regresa cursor a (0,0) */
		return false;
	}
	HAL_Delay(2U);                                    /* Clear Display requiere >1,52 ms */
	lcd_ready = true;
	lcd_box_chars_loaded = false;
	lcd_view = VIEW_RTC;                              /* Vista predeterminada al iniciar */
	(void)lcd_load_box_chars();                       /* Carga una sola vez los 7 bordes en CGRAM 0..6 */
	if (!lcd_write_line(0U, "LCD 2004A PCF8574") ||
		!lcd_write_line(1U, "I2C detectado") ||
		!lcd_write_line(2U, "PB8=SCL PB9=SDA") ||
		!lcd_write_line(3U, "Inicializacion OK")) {
		lcd_ready = false;
		return false;
	}
	return true;
}

/* Informa si la pantalla LCD fue detectada e inicializada. */
bool lcd_is_ready(void)
{
	return lcd_ready;
}

/* Las escrituras PCF8574 son bloqueantes y corren secuencialmente en app_loop(), nunca en IRQ. */
bool lcd_is_busy(void)
{
	return false;
}

/* Conservado por compatibilidad de interfaz; las funciones lcd_render_* ya actualizan la LCD. */
bool lcd_update(void)
{
	return lcd_ready;
}

/* Cambia la vista activa si está dentro del rango válido (VIEW_RTC..VIEW_SERVO). */
void lcd_set_view(lcd_view_t view)
{
	if ((uint32_t)view <= (uint32_t)VIEW_SERVO) {
		lcd_view = view;
	}
}

/* Devuelve la vista actualmente seleccionada. */
lcd_view_t lcd_get_view(void)
{
	return lcd_view;
}

/* Avanza a la siguiente vista en ciclo módulo 3 (invocado cuando el botón PB5 genera EXTI). */
void lcd_next_view(void)
{
	lcd_view = (lcd_view_t)(((uint32_t)lcd_view + 1U) % 3U);
}

/* Vista 1 (VIEW_RTC): muestra hora HH:MM:SS y fecha DD/MM/20AA leídas del DS1307. */
void lcd_render_rtc(const rtc_datetime_t *datetime)
{
	char time_text[LCD_COLUMNS + 1U];
	char date_text[LCD_COLUMNS + 1U];

	if (datetime == NULL) {                           /* Si el DS1307 está desconectado, muestra aviso limpio */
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

/*
 * Vista 2 (VIEW_JOYSTICK):
 * - Mitad izquierda (cols 0..10): etiquetas X/Y y barras bidireccionales centradas "[----|----]".
 * - Mitad derecha (cols 13..19, filas 0..3): cuadrado continuo de 4 filas (CGRAM 0..6) con punto 2x2 (CGRAM 7).
 */
void lcd_render_joystick(uint16_t adc_x, uint16_t adc_y)
{
	uint8_t screen[LCD_ROWS][LCD_COLUMNS];            /* Framebuffer textual/CGRAM completo de 4x20 celdas */
	uint8_t point_glyph[8] = { 0U };                  /* Mapa 5x8 dinámico que se escribirá en CGRAM 7 */
	int8_t bar_x = lcd_scale_joystick_bar(adc_x);     /* Nivel de la barra X (-4..+4, 0 en zona muerta) */
	int8_t bar_y = lcd_scale_joystick_bar(adc_y);     /* Nivel de la barra Y (-4..+4, 0 en zona muerta) */
	uint8_t pos_x = lcd_map_joystick_pos(adc_x, LCD_GRAPH_MAX_POS_X, false); /* Posición horizontal 0..21 */
	uint8_t pos_y = lcd_map_joystick_pos(adc_y, LCD_GRAPH_MAX_POS_Y, true);  /* Posición vertical 0..25 (invertida: +Y arriba) */
	uint8_t point_column;
	uint8_t point_row;
	uint8_t dot_x;
	uint8_t dot_y;
	uint8_t base_char;
	uint8_t dot_mask;
	uint8_t row;
	uint8_t column;

	if (!lcd_box_chars_loaded && !lcd_load_box_chars()) {
		return;
	}

	/* 1. Rellenar fondo en blanco y dibujar mitad izquierda (X, barra X, Y, barra Y) */
	memset(screen, ' ', sizeof screen);
	screen[0][0] = 'X';
	lcd_draw_centered_bar(screen[1], bar_x);
	screen[2][0] = 'Y';
	lcd_draw_centered_bar(screen[3], bar_y);

	/* 2. Dibujar el perímetro continuo del cuadrado en cols 13..19 usando CGRAM 0..6 */
	for (row = 0U; row < LCD_ROWS; row++) {
		for (column = 0U; column < LCD_GRAPH_WIDTH; column++) {
			uint8_t position = (uint8_t)(LCD_GRAPH_FIRST_COLUMN + column);
			if (row == 0U) {
				if (column == 0U) {
					screen[row][position] = LCD_CHAR_TOP_LEFT;
				} else if (column == (LCD_GRAPH_WIDTH - 1U)) {
					screen[row][position] = LCD_CHAR_TOP_RIGHT;
				} else {
					screen[row][position] = LCD_CHAR_TOP_EDGE;
				}
			} else if (row == (LCD_ROWS - 1U)) {
				if (column == 0U) {
					screen[row][position] = LCD_CHAR_BOT_LEFT;
				} else if (column == (LCD_GRAPH_WIDTH - 1U)) {
					screen[row][position] = LCD_CHAR_BOT_RIGHT;
				} else {
					screen[row][position] = LCD_CHAR_BOT_EDGE;
				}
			} else if ((column == 0U) || (column == (LCD_GRAPH_WIDTH - 1U))) {
				screen[row][position] = LCD_CHAR_VERT_EDGE;
			}
		}
	}

	/* 3. Convertir pos_x (0..21) a columna (13..19) y coordenada local dot_x (0..3) sin cruzar bordes */
	if (pos_x == 0U) {
		point_column = LCD_GRAPH_FIRST_COLUMN;        /* Columna 13: borde en x=2, punto en píxeles 3..4 */
		dot_x = 3U;
	} else if (pos_x == LCD_GRAPH_MAX_POS_X) {
		point_column = (uint8_t)(LCD_GRAPH_FIRST_COLUMN + LCD_GRAPH_WIDTH - 1U); /* Columna 19: punto en 0..1 */
		dot_x = 0U;
	} else {
		uint8_t inner_x = (uint8_t)(pos_x - 1U);      /* Columnas interiores 14..18 (4 posiciones cada una) */
		point_column = (uint8_t)(LCD_GRAPH_FIRST_COLUMN + 1U + (inner_x / 4U));
		dot_x = (uint8_t)(inner_x % 4U);
	}

	/* 4. Convertir pos_y (0..25) a fila (0..3) y coordenada local dot_y respetando bordes y=0 (fila 0) y y=7 (fila 3) */
	if (pos_y < 6U) {
		point_row = 0U;
		dot_y = (uint8_t)(pos_y + 1U);                /* Fila 0: píxeles 1..6 (debajo del borde superior y=0) */
	} else if (pos_y < 13U) {
		point_row = 1U;
		dot_y = (uint8_t)(pos_y - 6U);                /* Fila 1: píxeles 0..6 */
	} else if (pos_y < 20U) {
		point_row = 2U;
		dot_y = (uint8_t)(pos_y - 13U);               /* Fila 2: píxeles 0..6 */
	} else {
		point_row = 3U;
		dot_y = (uint8_t)(pos_y - 20U);               /* Fila 3: píxeles 0..5 (encima del borde inferior y=7) */
	}

	/* 5. Superponer el punto 2x2 sobre el glifo base de la celda destino y escribirlo en CGRAM 7 */
	base_char = screen[point_row][point_column];
	if (base_char < 7U) {                             /* Si cayó en una celda de borde, conserva su trazo */
		memcpy(point_glyph, lcd_box_glyphs[base_char], sizeof point_glyph);
	}
	dot_mask = (uint8_t)((1U << (4U - dot_x)) | (1U << (3U - dot_x))); /* 2 píxeles horizontales contiguos */
	point_glyph[dot_y] |= dot_mask;                   /* Fila superior del punto 2x2 */
	point_glyph[dot_y + 1U] |= dot_mask;              /* Fila inferior del punto 2x2 */
	screen[point_row][point_column] = LCD_CHAR_POINT; /* Reemplaza la celda por CGRAM 7 */

	/* 6. Actualizar CGRAM 7 y volcar las 4 filas completas a la LCD */
	if (lcd_write_custom_char(LCD_CHAR_POINT, point_glyph)) {
		for (row = 0U; row < LCD_ROWS; row++) {
			(void)lcd_write_row_data(row, screen[row]);
		}
	}
}

/* Vista 3 (VIEW_SERVO): muestra el ángulo actual (0..180) y si el control activo es joystick o Terminal. */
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
											 "Control: Terminal");
	(void)lcd_write_line(3U, "SW: cambiar vista");
}

/* Limpia toda la pantalla LCD con el comando HD44780 0x01. */
void lcd_clear(void)
{
	if (lcd_ready) {
		(void)lcd_send_command(0x01U);
	}
}

/* Envía un solo byte al puerto de salida de 8 bits del expansor PCF8574 por I2C1. */
static bool lcd_write_expander(uint8_t value)
{
	return HAL_I2C_Master_Transmit(&hi2c1, lcd_i2c_address, &value, 1U,
								  LCD_REFRESH_TIMEOUT) == HAL_OK;
}

/* Envía un nibble (4 bits) a D4..D7 generando un pulso en E (Enable = 1 luego 0) con Backlight encendido. */
static bool lcd_write_nibble(uint8_t nibble, bool register_select)
{
	uint8_t value = (uint8_t)((nibble << 4U) | LCD_PIN_BACKLIGHT); /* Coloca el nibble en P4..P7 y enciende BL */
	if (register_select) {
		value |= LCD_PIN_RS;                                       /* RS = 1 para datos, RS = 0 para comandos */
	}
	return lcd_write_expander((uint8_t)(value | LCD_PIN_ENABLE)) && /* Sube E para presentar el nibble */
		   lcd_write_expander(value);                               /* Baja E: el HD44780 captura el nibble en flanco de bajada */
}

/* En modo 4 bits, cada byte se transmite en dos nibbles consecutivos: primero el alto (bits 7..4) y luego el bajo (3..0). */
static bool lcd_send_byte(uint8_t value, bool register_select)
{
	return lcd_write_nibble((uint8_t)(value >> 4U), register_select) &&
		   lcd_write_nibble((uint8_t)(value & 0x0FU), register_select);
}

/* Envía una instrucción de control al HD44780 (RS = 0); Clear (0x01) y Home (0x02) requieren pausa de 2 ms. */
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

/* Escribe una cadena C en una fila (0..3) rellenando con espacios hasta completar 20 columnas (borra texto viejo sin parpadeo). */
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

/*
 * Posiciona el cursor en la dirección DDRAM de la fila (0x00, 0x40, 0x14, 0x54) y envía
 * los 20 caracteres en una sola ráfaga I2C de 80 bytes (4 bytes PCF8574 por carácter).
 * Acepta códigos 0..7 de CGRAM (incluyendo el código 0x00 sin confundirlo con fin de cadena).
 */
static bool lcd_write_row_data(uint8_t row, const uint8_t data[LCD_COLUMNS])
{
	static const uint8_t row_address[LCD_ROWS] = { 0x00U, 0x40U, 0x14U, 0x54U }; /* Mapa DDRAM estándar 20x4 */
	uint8_t data_packet[LCD_COLUMNS * 4U];            /* 20 caracteres x (2 nibbles x 2 estados de E) = 80 bytes */
	uint8_t packet_index = 0U;
	uint8_t column;

	if (!lcd_ready || (row >= LCD_ROWS) || (data == NULL) ||
		!lcd_send_command((uint8_t)(0x80U | row_address[row]))) { /* Comando Set DDRAM Address (0x80 | offset) */
		return false;
	}
	for (column = 0U; column < LCD_COLUMNS; column++) {
		uint8_t character = data[column];
		uint8_t upper_nibble = (uint8_t)((character & 0xF0U) |
										 LCD_PIN_RS | LCD_PIN_BACKLIGHT);
		uint8_t lower_nibble = (uint8_t)((character << 4U) |
										 LCD_PIN_RS | LCD_PIN_BACKLIGHT);
		data_packet[packet_index++] = (uint8_t)(upper_nibble | LCD_PIN_ENABLE); /* Nibble alto, E=1 */
		data_packet[packet_index++] = upper_nibble;                             /* Nibble alto, E=0 */
		data_packet[packet_index++] = (uint8_t)(lower_nibble | LCD_PIN_ENABLE); /* Nibble bajo, E=1 */
		data_packet[packet_index++] = lower_nibble;                             /* Nibble bajo, E=0 */
	}
	return HAL_I2C_Master_Transmit(&hi2c1, lcd_i2c_address, data_packet,
								  packet_index, LCD_REFRESH_TIMEOUT) == HAL_OK;
}

/* Programa uno de los 8 caracteres personalizados de la CGRAM (index 0..7, 8 filas de 5 píxeles) en una ráfaga I2C. */
static bool lcd_write_custom_char(uint8_t index, const uint8_t glyph[8])
{
	uint8_t data_packet[8U * 4U];                     /* 8 filas de píxeles x 4 bytes PCF8574 = 32 bytes */
	uint8_t packet_index = 0U;
	uint8_t row;

	if ((index > 7U) || (glyph == NULL) ||
		!lcd_send_command((uint8_t)(0x40U | (index << 3U)))) { /* Comando Set CGRAM Address (0x40 | index*8) */
		return false;
	}
	for (row = 0U; row < 8U; row++) {
		uint8_t value = (uint8_t)(glyph[row] & 0x1FU); /* Solo los 5 bits menos significativos son visibles */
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

/* Carga una sola vez los 7 glifos de borde continuo del cuadro en CGRAM 0..6. */
static bool lcd_load_box_chars(void)
{
	uint8_t index;

	for (index = 0U; index < 7U; index++) {
		if (!lcd_write_custom_char(index, lcd_box_glyphs[index])) {
			return false;
		}
	}
	lcd_box_chars_loaded = true;
	return true;
}

/* Convierte el valor ADC (0..4095) a pasos de barra (-4..+4) con zona muerta de +-400 cuentas alrededor de 2048. */
static int8_t lcd_scale_joystick_bar(uint16_t adc_value)
{
	int32_t offset = (int32_t)adc_value - JOYSTICK_ADC_CENTER;
	int32_t magnitude;
	int32_t range;
	int32_t steps;

	if (offset > JOYSTICK_ADC_DEADZONE) {
		magnitude = offset - JOYSTICK_ADC_DEADZONE;
		range = 2047 - JOYSTICK_ADC_DEADZONE;
		steps = ((magnitude * (int32_t)LCD_BAR_HALF_STEPS) + (range - 1)) / range; /* Redondeo hacia arriba: 1..4 */
		if (steps > (int32_t)LCD_BAR_HALF_STEPS) {
			steps = (int32_t)LCD_BAR_HALF_STEPS;
		}
		return (int8_t)steps;
	}
	if (offset < -JOYSTICK_ADC_DEADZONE) {
		magnitude = -offset - JOYSTICK_ADC_DEADZONE;
		range = 2048 - JOYSTICK_ADC_DEADZONE;
		steps = ((magnitude * (int32_t)LCD_BAR_HALF_STEPS) + (range - 1)) / range;
		if (steps > (int32_t)LCD_BAR_HALF_STEPS) {
			steps = (int32_t)LCD_BAR_HALF_STEPS;
		}
		return (int8_t)(-steps);
	}
	return 0; /* Dentro de la zona muerta: barra centrada en reposo */
}

/* Mapea el eje ADC (0..4095) a una posición discreta [0..max_pos] centrada en reposo; invert=true invierte Y. */
static uint8_t lcd_map_joystick_pos(uint16_t adc_value, uint8_t max_pos,
									bool invert)
{
	int32_t offset = (int32_t)adc_value - JOYSTICK_ADC_CENTER;
	uint8_t center = (uint8_t)(max_pos / 2U);
	int32_t pos = (int32_t)center;

	if (offset > JOYSTICK_ADC_DEADZONE) {
		int32_t magnitude = offset - JOYSTICK_ADC_DEADZONE;
		int32_t range = 2047 - JOYSTICK_ADC_DEADZONE;
		int32_t span = invert ? (int32_t)center : (int32_t)(max_pos - center);
		int32_t delta = (magnitude * span) / range;
		pos = invert ? ((int32_t)center - delta) : ((int32_t)center + delta);
	} else if (offset < -JOYSTICK_ADC_DEADZONE) {
		int32_t magnitude = -offset - JOYSTICK_ADC_DEADZONE;
		int32_t range = 2048 - JOYSTICK_ADC_DEADZONE;
		int32_t span = invert ? (int32_t)(max_pos - center) : (int32_t)center;
		int32_t delta = (magnitude * span) / range;
		pos = invert ? ((int32_t)center + delta) : ((int32_t)center - delta);
	}

	if (pos < 0) {
		return 0U;
	}
	if (pos > (int32_t)max_pos) {
		return max_pos;
	}
	return (uint8_t)pos;
}

/* Dibuja la barra centrada "[----|----]" en columnas 0..10 y rellena bloques sólidos (0xFF) a izq o der según level. */
static void lcd_draw_centered_bar(uint8_t row_buf[LCD_COLUMNS], int8_t level)
{
	uint8_t col;

	row_buf[0] = '[';                                 /* Extremo izquierdo de la barra */
	for (col = 1U; col < LCD_BAR_CENTER_COL; col++) {
		row_buf[col] = '-';                           /* 4 espacios negativos (cols 1..4) */
	}
	row_buf[LCD_BAR_CENTER_COL] = '|';                /* Marca fija de reposo en el centro (col 5) */
	for (col = (uint8_t)(LCD_BAR_CENTER_COL + 1U);
		 col <= (uint8_t)(LCD_BAR_CENTER_COL + LCD_BAR_HALF_STEPS); col++) {
		row_buf[col] = '-';                           /* 4 espacios positivos (cols 6..9) */
	}
	row_buf[LCD_BAR_CENTER_COL + LCD_BAR_HALF_STEPS + 1U] = ']'; /* Extremo derecho (col 10) */

	if (level > 0) {                                  /* Desplazamiento positivo: rellena hacia la derecha del '|' */
		for (int8_t step = 1; step <= level; step++) {
			row_buf[LCD_BAR_CENTER_COL + (uint8_t)step] = LCD_CHAR_FULL_BLOCK;
		}
	} else if (level < 0) {                           /* Desplazamiento negativo: rellena hacia la izquierda del '|' */
		for (int8_t step = 1; step <= -level; step++) {
			row_buf[LCD_BAR_CENTER_COL - (uint8_t)step] = LCD_CHAR_FULL_BLOCK;
		}
	}
}
