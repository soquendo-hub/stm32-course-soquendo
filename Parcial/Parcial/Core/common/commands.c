/* Ejecuta los comandos del parcial y prepara respuestas para el transporte UART.
 * Autor: Steven Arley Oquendo Rave
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "commands.h"
#include "adc.h"
#include "heartbeat.h"
#include "lcd.h"
#include "rtc.h"
#include "servo.h"

/* Deben coincidir con el estado inicial configurado en SystemClock_Config(). */
static uint32_t mco_source = RCC_MCO1SOURCE_PLLCLK;
static uint32_t mco_prescaler = RCC_MCODIV_5;
static bool adc_send_requested = false;
static bool adc_capture_requested = false;

/* Manejadores privados: preparan respuesta, pero no escriben directamente a UART. */
static void cmd_blinky(const cmd_t *cmd, char *reply, size_t size);
static void cmd_mco(const cmd_t *cmd, char *reply, size_t size);
static void cmd_rtc(const cmd_t *cmd, char *reply, size_t size);
static void cmd_servo(const cmd_t *cmd, char *reply, size_t size);
static void cmd_adc(const cmd_t *cmd, char *reply, size_t size);
static void cmd_lcd(const cmd_t *cmd, char *reply, size_t size);
/* Utilidades para validar números y traducir los valores del protocolo MCO de HAL. */
static bool parse_unsigned(const char *text, unsigned long *value);
static bool parse_fixed_date(const char *text, uint8_t *day,
							 uint8_t *month, uint8_t *year);
static bool parse_fixed_time(const char *text, uint8_t *hours,
							 uint8_t *minutes, uint8_t *seconds);
static bool is_digit(char character);
static uint32_t mco_divider_from_number(unsigned long number);
static const char *mco_source_name(uint32_t source);
static const char *mco_divider_name(uint32_t divider);

/*
 * Ejecuta la acción identificada por el parser. La respuesta queda en reply;
 * app.c se encarga de encolarla y enviarla por DMA.
 */
void commands_execute(const cmd_t *cmd, char *reply, size_t reply_size)
{
    /* No se puede escribir una respuesta si los argumentos de salida no sirven. */
    if ((cmd == NULL) || (reply == NULL) || (reply_size == 0U)) {
        return;
    }

    /* Rechazar antes del switch evita que un manejador use argumentos truncados. */
    if (cmd->too_many_args) {
        (void)snprintf(reply, reply_size, "error: too many arguments");
        return;
    }

    /* Cada case delega validaciones específicas al manejador correspondiente. */
    switch (cmd->id) {
    case CMD_HELP:
        /* Alinear cada sintaxis en una columna y terminar cada entrada con CRLF. */
        (void)snprintf(reply, reply_size,
                       "Comandos disponibles:\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s\r\n"
                       "  %-26s %s",
                       "help", "Muestra los comandos disponibles.",
                       "blinky <ms>", "Configura el intervalo entre 50 y 5000 ms.",
                       "MCO SOURCE STATUS", "Consulta la fuente y el preescaler actuales.",
                       "MCO SOURCE <HSI|LSE|PLL>", "Selecciona la fuente del MCO.",
                       "MCO PRE <1..5>", "Configura el preescaler del MCO.",
                       "RTC SET DATE DD/MM/AA", "Configura la fecha del RTC.",
                       "RTC SET TIME HH:MM:SS", "Configura la hora del RTC.",
                       "RTC GET DATE", "Consulta la fecha del RTC.",
                       "RTC GET TIME", "Consulta la hora del RTC.",
                       "ADC CAPTURE", "Inicia 512 muestras por cada canal.",
                       "ADC SEND", "Envía por UART los datos adquiridos.",
                       "ADC STATUS", "Muestra frecuencia y estado de la captura.",
                       "ADC RATE <10..40>", "Configura el muestreo entre 10 y 40 kHz; predeterminado: 20 kHz.",
                       "SERVO MANUAL ON|OFF", "Activa o desactiva el control con joystick.",
                       "SERVO SET <0..180>", "Establece el ángulo del servo en grados.",
                       "LCD VIEW RTC", "Muestra fecha y hora; es la vista predeterminada.",
                       "LCD VIEW JOYSTICK", "Muestra X/Y (-10..10) y el punto del joystick.",
                       "LCD VIEW SERVO", "Muestra ángulo del servo y modo de control.");
        break;
    case CMD_BLINKY:
        /* Cambiar el intervalo entre toggles del LED PH1. */
        cmd_blinky(cmd, reply, reply_size);
        break;
    case CMD_MCO:
        /* Seleccionar fuente/divisor y actualizar la salida MCO1 de PA8. */
        cmd_mco(cmd, reply, reply_size);
        break;
    case CMD_RTC:
        /* Leer o actualizar fecha y hora del Tiny RTC por I2C1. */
        cmd_rtc(cmd, reply, reply_size);
        break;
    case CMD_SERVO:
        /* Actualizar ángulo PWM o el estado de la bandera de control manual. */
        cmd_servo(cmd, reply, reply_size);
        break;
    case CMD_ADC:
        /* Configurar rate, capturar o pedir a app que emita los datos CSV. */
        cmd_adc(cmd, reply, reply_size);
        break;
    case CMD_LCD:
        /* Seleccionar la vista que app_loop dibujará en su siguiente refresco. */
        cmd_lcd(cmd, reply, reply_size);
        break;
    case CMD_UNKNOWN:
    default:
        /* Incluir el texto recibido ayuda a detectar errores de escritura. */
        (void)snprintf(reply, reply_size,
                       "error: unknown command '%s' (type help)", cmd->name);
        break;
    }
}

/* Entrega una sola vez a app_loop la solicitud de transmitir las 512 filas. */
bool commands_take_adc_send_request(void)
{
	bool request = adc_send_requested;
	adc_send_requested = false;
	return request;
}

/* Entrega una vez a la FSM la solicitud de iniciar la captura por ADC/DMA. */
bool commands_take_adc_capture_request(void)
{
	bool request = adc_capture_requested;
	adc_capture_requested = false;
	return request;
}

/* "blinky <ms>": valida rango y formato antes de pedir el cambio al heartbeat. */
static void cmd_blinky(const cmd_t *cmd, char *reply, size_t size)
{
    unsigned long period_ms;

    /* El comando acepta exactamente un argumento: el intervalo en milisegundos. */
    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: blinky <50..5000 ms>");
    } else if (!parse_unsigned(cmd->argv[0], &period_ms)) {
        /* Rechazar letras, signo negativo y argumentos vacíos. */
        (void)snprintf(reply, size, "error: expected an unsigned integer");
    } else if ((period_ms < HEARTBEAT_MIN_MS) ||
               (period_ms > HEARTBEAT_MAX_MS)) {
        /* El límite mantiene el heartbeat dentro del rango documentado. */
        (void)snprintf(reply, size, "error: blinky accepts 50 to 5000 ms");
    } else if (!heartbeat_set_period((uint32_t)period_ms)) {
        /* Comprobar también el resultado del módulo que programa TIM2. */
        (void)snprintf(reply, size, "error: heartbeat update failed");
    } else {
        /* Confirmar el valor que quedó aplicado. */
        (void)snprintf(reply, size, "ok: blinky %lu ms", period_ms);
    }
}

/*
 * "MCO SOURCE <HSI|LSE|PLL>", "MCO PRE <1..5>" y "MCO SOURCE STATUS".
 * Cada modificación conserva la otra opción y vuelve a configurar MCO1.
 */
static void cmd_mco(const cmd_t *cmd, char *reply, size_t size)
{
    /* STATUS consulta el estado guardado sin cambiar la salida física. */
    if ((cmd->argc == 2U) && (strcmp(cmd->argv[0], "SOURCE") == 0) &&
        (strcmp(cmd->argv[1], "STATUS") == 0)) {
        (void)snprintf(reply, size, "MCO source %s, prescaler %s",
                       mco_source_name(mco_source),
                       mco_divider_name(mco_prescaler));
    } else if ((cmd->argc == 2U) &&
               (strcmp(cmd->argv[0], "SOURCE") == 0)) {
        uint32_t requested_source;

        /* Traducir los nombres del protocolo a las constantes de la HAL. */
        if (strcmp(cmd->argv[1], "HSI") == 0) {
            requested_source = RCC_MCO1SOURCE_HSI;
        } else if (strcmp(cmd->argv[1], "LSE") == 0) {
            requested_source = RCC_MCO1SOURCE_LSE;
        } else if (strcmp(cmd->argv[1], "PLL") == 0) {
            requested_source = RCC_MCO1SOURCE_PLLCLK;
        } else {
            (void)snprintf(reply, size,
                           "usage: MCO SOURCE <HSI|LSE|PLL|STATUS>");
            return;
        }

        /* Guardar la nueva fuente y aplicar fuente + divisor actual en PA8. */
        mco_source = requested_source;
        HAL_RCC_MCOConfig(RCC_MCO1, mco_source, mco_prescaler);
        (void)snprintf(reply, size, "ok: MCO source %s",
                       mco_source_name(mco_source));
    } else if ((cmd->argc == 2U) &&
               (strcmp(cmd->argv[0], "PRE") == 0)) {
        unsigned long divider_number;

        /* Convertir y validar el divisor antes de tocar el estado global. */
        if (!parse_unsigned(cmd->argv[1], &divider_number) ||
            (divider_number < 1UL) || (divider_number > 5UL)) {
            (void)snprintf(reply, size, "usage: MCO PRE <1..5>");
            return;
        }

        /* Actualizar divisor, conservando la fuente seleccionada actualmente. */
        mco_prescaler = mco_divider_from_number(divider_number);
        HAL_RCC_MCOConfig(RCC_MCO1, mco_source, mco_prescaler);
        (void)snprintf(reply, size, "ok: MCO prescaler /%lu",
                       divider_number);
    } else {
        /* Cualquier forma no reconocida recibe la sintaxis válida como ayuda. */
        (void)snprintf(reply, size,
                       "usage: MCO SOURCE <HSI|LSE|PLL|STATUS> or MCO PRE <1..5>");
    }
}

/*
 * Atiende RTC SET DATE/TIME y RTC GET DATE/TIME. El driver conserva los
 * detalles de registros y BCD; este manejador solo interpreta el protocolo UART.
 */
static void cmd_rtc(const cmd_t *cmd, char *reply, size_t size)
{
	/* El LCD puede estar usando I2C1 por IRQ; el usuario puede reintentar. */
	if (lcd_is_busy()) {
		(void)snprintf(reply, size, "error: I2C busy with LCD transfer; retry RTC command");
		return;
	}
	if (!rtc_is_ready()) {
		(void)snprintf(reply, size, "error: RTC not ready; check I2C and DS1307");
		return;
	}

	if ((cmd->argc == 3U) && (strcmp(cmd->argv[0], "SET") == 0) &&
		(strcmp(cmd->argv[1], "DATE") == 0)) {
		uint8_t day;
		uint8_t month;
		uint8_t year;

		/* Se exige DD/MM/AA con dos dígitos por campo para evitar lecturas ambiguas. */
		if (!parse_fixed_date(cmd->argv[2], &day, &month, &year)) {
			(void)snprintf(reply, size, "usage: RTC SET DATE DD/MM/AA");
		} else if (!rtc_set_date(day, month, year)) {
			(void)snprintf(reply, size, "error: invalid date or I2C write failed");
		} else {
			(void)snprintf(reply, size, "ok: RTC date %02u/%02u/%02u",
						   (unsigned int)day, (unsigned int)month,
						   (unsigned int)year);
		}
	} else if ((cmd->argc == 3U) && (strcmp(cmd->argv[0], "SET") == 0) &&
			   (strcmp(cmd->argv[1], "TIME") == 0)) {
		uint8_t hours;
		uint8_t minutes;
		uint8_t seconds;

		/* El reloj DS1307 se configura en 24 h con el formato HH:MM:SS. */
		if (!parse_fixed_time(cmd->argv[2], &hours, &minutes, &seconds)) {
			(void)snprintf(reply, size, "usage: RTC SET TIME HH:MM:SS");
		} else if (!rtc_set_time(hours, minutes, seconds)) {
			(void)snprintf(reply, size, "error: invalid time or I2C write failed");
		} else {
			(void)snprintf(reply, size, "ok: RTC time %02u:%02u:%02u",
						   (unsigned int)hours, (unsigned int)minutes,
						   (unsigned int)seconds);
		}
	} else if ((cmd->argc == 2U) && (strcmp(cmd->argv[0], "GET") == 0) &&
			   ((strcmp(cmd->argv[1], "DATE") == 0) ||
				(strcmp(cmd->argv[1], "TIME") == 0))) {
		rtc_datetime_t datetime;

		/* rtc_get_datetime lee los siete registros en una sola ráfaga I2C. */
		if (!rtc_get_datetime(&datetime)) {
			(void)snprintf(reply, size, "error: RTC read failed");
		} else if (strcmp(cmd->argv[1], "DATE") == 0) {
			(void)snprintf(reply, size, "%02u/%02u/%02u",
						   (unsigned int)datetime.day,
						   (unsigned int)datetime.month,
						   (unsigned int)datetime.year);
		} else {
			(void)snprintf(reply, size, "%02u:%02u:%02u",
						   (unsigned int)datetime.hours,
						   (unsigned int)datetime.minutes,
						   (unsigned int)datetime.seconds);
		}
	} else {
		(void)snprintf(reply, size,
					   "usage: RTC SET DATE DD/MM/AA | SET TIME HH:MM:SS | GET DATE|TIME");
	}
}

/* Configura ángulo del servo o actualiza solo la bandera manual solicitada. */
static void cmd_servo(const cmd_t *cmd, char *reply, size_t size)
{
	if ((cmd->argc == 2U) && (strcmp(cmd->argv[0], "SET") == 0)) {
		unsigned long angle;

		if (!parse_unsigned(cmd->argv[1], &angle) || (angle > 180UL)) {
			(void)snprintf(reply, size, "usage: SERVO SET <0..180>");
		} else if (!servo_set_angle((uint32_t)angle)) {
			(void)snprintf(reply, size, "error: servo is not initialized");
		} else {
			(void)snprintf(reply, size, "ok: servo %lu degrees", angle);
		}
	} else if ((cmd->argc == 2U) &&
			   (strcmp(cmd->argv[0], "MANUAL") == 0)) {
		if (strcmp(cmd->argv[1], "ON") == 0) {
			servo_set_manual(true);
			(void)snprintf(reply, size, "ok: servo manual ON");
		} else if (strcmp(cmd->argv[1], "OFF") == 0) {
			servo_set_manual(false);
			(void)snprintf(reply, size, "ok: servo manual OFF");
		} else {
			(void)snprintf(reply, size, "usage: SERVO MANUAL ON|OFF");
		}
	} else {
		(void)snprintf(reply, size,
					   "usage: SERVO SET <0..180> or SERVO MANUAL ON|OFF");
	}
}

/* Implementa ADC CAPTURE, STATUS, RATE y SEND sin bloquear la cola UART. */
static void cmd_adc(const cmd_t *cmd, char *reply, size_t size)
{
	if ((cmd->argc == 1U) && (strcmp(cmd->argv[0], "CAPTURE") == 0)) {
		if (adc_capture_is_busy() || adc_capture_data_pending() ||
			adc_capture_requested || adc_is_csv_sending()) {
			(void)snprintf(reply, size,
					   "error: ADC capture, processing, or CSV is busy");
		} else {
			adc_capture_requested = true;
			(void)snprintf(reply, size, "ok: ADC capture queued, 512 X/Y samples");
		}
	} else if ((cmd->argc == 1U) && (strcmp(cmd->argv[0], "STATUS") == 0)) {
		if (adc_capture_is_busy()) {
			(void)snprintf(reply, size, "ADC %lu kHz, capture busy",
						   (unsigned long)adc_get_rate_khz());
		} else if (adc_capture_is_done()) {
			(void)snprintf(reply, size, "ADC %lu kHz, capture ready",
						   (unsigned long)adc_get_rate_khz());
		} else {
			(void)snprintf(reply, size, "ADC %lu kHz, no capture yet",
						   (unsigned long)adc_get_rate_khz());
		}
	} else if ((cmd->argc == 2U) && (strcmp(cmd->argv[0], "RATE") == 0)) {
		unsigned long rate_khz;

		if (!parse_unsigned(cmd->argv[1], &rate_khz) ||
			(rate_khz < 10UL) || (rate_khz > 40UL)) {
			(void)snprintf(reply, size, "usage: ADC RATE <10..40> kHz");
		} else if (!adc_set_rate_khz((uint32_t)rate_khz)) {
			(void)snprintf(reply, size, "error: ADC busy or rate update failed");
		} else {
			(void)snprintf(reply, size, "ok: ADC rate %lu kHz", rate_khz);
		}
	} else if ((cmd->argc == 1U) && (strcmp(cmd->argv[0], "SEND") == 0)) {
		if (!adc_capture_is_done()) {
			(void)snprintf(reply, size, "error: capture data is not ready");
		} else if (adc_is_csv_sending()) {
			(void)snprintf(reply, size, "error: CSV transfer already active");
		} else {
			adc_set_csv_sending(true);
			adc_send_requested = true;
			(void)snprintf(reply, size, "ok: sending 512 CSV rows");
		}
	} else {
		(void)snprintf(reply, size,
					   "usage: ADC CAPTURE|STATUS|SEND or ADC RATE <10..40>");
	}
}

/* Selecciona una de las tres vistas; dibujar y enviar queda a cargo de app_loop. */
static void cmd_lcd(const cmd_t *cmd, char *reply, size_t size)
{
	lcd_view_t requested_view;

	if ((cmd->argc != 2U) || (strcmp(cmd->argv[0], "VIEW") != 0)) {
		(void)snprintf(reply, size,
					   "usage: LCD VIEW RTC|JOYSTICK|SERVO");
		return;
	}

	if (strcmp(cmd->argv[1], "RTC") == 0) {
		requested_view = VIEW_RTC;
	} else if (strcmp(cmd->argv[1], "JOYSTICK") == 0) {
		requested_view = VIEW_JOYSTICK;
	} else if (strcmp(cmd->argv[1], "SERVO") == 0) {
		requested_view = VIEW_SERVO;
	} else {
		(void)snprintf(reply, size,
					   "usage: LCD VIEW RTC|JOYSTICK|SERVO");
		return;
	}

	if (!lcd_is_ready()) {
		(void)snprintf(reply, size,
					   "error: PCF8574 LCD not detected at I2C 0x20-0x27/0x38-0x3F");
		return;
	}

	lcd_set_view(requested_view);
	(void)snprintf(reply, size, "ok: LCD view %s", cmd->argv[1]);
}

/* Analiza DD/MM/AA: longitud, separadores y cada uno de los seis dígitos. */
static bool parse_fixed_date(const char *text, uint8_t *day,
							 uint8_t *month, uint8_t *year)
{
	if ((strlen(text) != 8U) || (text[2] != '/') || (text[5] != '/') ||
		!is_digit(text[0]) || !is_digit(text[1]) ||
		!is_digit(text[3]) || !is_digit(text[4]) ||
		!is_digit(text[6]) || !is_digit(text[7])) {
		return false;
	}

	*day = (uint8_t)(((text[0] - '0') * 10) + (text[1] - '0'));
	*month = (uint8_t)(((text[3] - '0') * 10) + (text[4] - '0'));
	*year = (uint8_t)(((text[6] - '0') * 10) + (text[7] - '0'));
	return true;
}

/* Analiza HH:MM:SS con dos dígitos por campo y separadores exactos. */
static bool parse_fixed_time(const char *text, uint8_t *hours,
							 uint8_t *minutes, uint8_t *seconds)
{
	if ((strlen(text) != 8U) || (text[2] != ':') || (text[5] != ':') ||
		!is_digit(text[0]) || !is_digit(text[1]) ||
		!is_digit(text[3]) || !is_digit(text[4]) ||
		!is_digit(text[6]) || !is_digit(text[7])) {
		return false;
	}

	*hours = (uint8_t)(((text[0] - '0') * 10) + (text[1] - '0'));
	*minutes = (uint8_t)(((text[3] - '0') * 10) + (text[4] - '0'));
	*seconds = (uint8_t)(((text[6] - '0') * 10) + (text[7] - '0'));
	return true;
}

/* Evita que la conversión de caracteres a números acepte signos o letras. */
static bool is_digit(char character)
{
	return (character >= '0') && (character <= '9');
}

/* Convierte una cadena decimal completa a unsigned long; no acepta sufijos. */
static bool parse_unsigned(const char *text, unsigned long *value)
{
    char *end = NULL;
    unsigned long parsed_value;

    /* strtoul puede aceptar signo menos; se rechaza explícitamente aquí. */
    if ((text == NULL) || (*text == '\0') || (*text == '-')) {
        return false;
    }

    parsed_value = strtoul(text, &end, 10);
    if ((end == text) || (*end != '\0')) {
        return false;
    }

    *value = parsed_value;                 /* entregar el valor solo tras validar toda la cadena */
    return true;
}

/* Convierte los divisores permitidos por el comando a las constantes HAL. */
static uint32_t mco_divider_from_number(unsigned long number)
{
    switch (number) {
    case 1UL: return RCC_MCODIV_1;
    case 2UL: return RCC_MCODIV_2;
    case 3UL: return RCC_MCODIV_3;
    case 4UL: return RCC_MCODIV_4;
    case 5UL: return RCC_MCODIV_5;
    default:  return RCC_MCODIV_1;
    }
}

/* Devuelve la etiqueta visible correspondiente a una fuente MCO guardada. */
static const char *mco_source_name(uint32_t source)
{
    switch (source) {
    case RCC_MCO1SOURCE_HSI:    return "HSI";
    case RCC_MCO1SOURCE_LSE:    return "LSE";
    case RCC_MCO1SOURCE_PLLCLK: return "PLL";
    default:                    return "unknown";
    }
}

/* Devuelve el divisor en formato legible para MCO SOURCE STATUS. */
static const char *mco_divider_name(uint32_t divider)
{
    switch (divider) {
    case RCC_MCODIV_1: return "/1";
    case RCC_MCODIV_2: return "/2";
    case RCC_MCODIV_3: return "/3";
    case RCC_MCODIV_4: return "/4";
    case RCC_MCODIV_5: return "/5";
    default:           return "unknown";
    }
}
