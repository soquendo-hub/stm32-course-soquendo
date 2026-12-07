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


static uint32_t mco_source = RCC_MCO1SOURCE_PLLCLK; /* Fuente actual sacada por PA8 (HSI, LSE o PLL) */
static uint32_t mco_prescaler = RCC_MCODIV_5;       /* Divisor actual de MCO1 (/1 a /5 en RCC_CFGR.MCO1PRE) */
static bool adc_send_requested = false;
static bool adc_capture_requested = false;

/* Manejadores privados: preparan respuesta, pero no escriben directamente a UART. */
static void cmd_blinky(const cmd_t *cmd, char *reply, size_t size);
static void cmd_mco(const cmd_t *cmd, char *reply, size_t size);    /* Procesa MCO SOURCE <...> y MCO PRE <1..5> */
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
static uint32_t mco_divider_from_number(unsigned long number);      /* Traduce 1..5 a RCC_MCODIV_1..5 de HAL */
static const char *mco_source_name(uint32_t source);                /* Traduce la constante de fuente HAL a "HSI"/"LSE"/"PLL" */
static const char *mco_divider_name(uint32_t divider);              /* Traduce la constante de divisor HAL a "/1".."/5" */

/*
 * Ejecuta la acción identificada por el parser. La respuesta queda en reply;
 * app.c se encarga de encolarla y enviarla por DMA.
 */
void commands_execute(const cmd_t *cmd, char *reply, size_t reply_size)
{
    /* Protección contra punteros nulos o buffer sin espacio para escribir siquiera '\0'. */
    if ((cmd == NULL) || (reply == NULL) || (reply_size == 0U)) {
        return;
    }

    /* Si el parser detectó más de CMD_MAX_ARGS (4) argumentos, rechaza la orden antes de procesarla. */
    if (cmd->too_many_args) {
        (void)snprintf(reply, reply_size, "error: too many arguments"); /* Escribe el error seguro dentro de reply_size */
        return;
    }

    /* Despacha según el cmd_id_t asignado por cmd_parse(); cada manejador valida sus subcomandos y rangos. */
    switch (cmd->id) {
    case CMD_HELP:
        /* Construye la tabla de ayuda en reply[] (cabe en TX_BUF_SIZE = 1536 B); %-26s alinea a la izquierda en 26 columnas. */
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
                       "MCO STATUS", "Consulta la fuente y el preescaler actuales.",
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
                       "SERVO JOYSTICK ON|OFF", "Activa o desactiva el control con joystick.",
                       "SERVO SET <0..180>", "Establece el ángulo del servo en grados.",
                       "LCD VIEW RTC", "Muestra fecha y hora; es la vista predeterminada.",
                       "LCD VIEW JOYSTICK", "Muestra barras X/Y y el punto del joystick.",
                       "LCD VIEW SERVO", "Muestra ángulo del servo y modo de control.");
        break;
    case CMD_BLINKY:
        /* Cambiar el intervalo entre toggles del LED PH1. */
        cmd_blinky(cmd, reply, reply_size);
        break;
    case CMD_MCO:
        /* Consulta el estado de MCO1 o actualiza fuente/divisor en RCC->CFGR (pin PA8). */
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
        /* Si la primera palabra no estaba en cmd_table[], muestra exactamente qué recibió para facilitar corrección. */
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

/* "blinky <ms>": valida rango y formato antes de pedir el cambio de ARR de TIM2 al módulo heartbeat. */
static void cmd_blinky(const cmd_t *cmd, char *reply, size_t size)
{
    unsigned long period_ms; /* Valor numérico en ms extraído del texto recibido por UART */

    /* El comando acepta exactamente un argumento: el intervalo en milisegundos entre toggles de PH1. */
    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: blinky <50..5000 ms>");
    } else if (!parse_unsigned(cmd->argv[0], &period_ms)) {
        /* Rechazar letras, signo negativo y argumentos vacíos antes de convertir. */
        (void)snprintf(reply, size, "error: expected an unsigned integer");
    } else if ((period_ms < HEARTBEAT_MIN_MS) ||
               (period_ms > HEARTBEAT_MAX_MS)) {
        /* Mantener el intervalo de PH1 entre 50 ms y 5000 ms para que el parpadeo sea verificable. */
        (void)snprintf(reply, size, "error: blinky accepts 50 to 5000 ms");
    } else if (!heartbeat_set_period((uint32_t)period_ms)) {
        /* Actualiza TIM2->ARR mediante heartbeat_set_period() y comprueba que se aceptó. */
        (void)snprintf(reply, size, "error: heartbeat update failed");
    } else {
        /* Confirmar por UART el nuevo intervalo de conmutación aplicado al LED PH1. */
        (void)snprintf(reply, size, "ok: blinky %lu ms", period_ms);
    }
}

/*
 * Maneja los tres subcomandos de MCO1 (pin PA8):
 *   - "MCO STATUS"                 -> reporta la fuente y el divisor actuales.
 *   - "MCO SOURCE <HSI|LSE|PLL>"   -> cambia los bits MCO1 de RCC->CFGR manteniendo el divisor actual.
 *   - "MCO PRE <1..5>"             -> cambia los bits MCO1PRE de RCC->CFGR manteniendo la fuente actual.
 */
static void cmd_mco(const cmd_t *cmd, char *reply, size_t size)
{
    /* 1. Consulta de estado ("MCO STATUS"): lee las variables espejo sin tocar hardware */
    if ((cmd->argc == 1U) && (strcmp(cmd->argv[0], "STATUS") == 0)) {
        (void)snprintf(reply, size, "MCO source %s, prescaler %s",
                       mco_source_name(mco_source),          /* Convierte la constante HAL en "HSI", "LSE" o "PLL" */
                       mco_divider_name(mco_prescaler));     /* Convierte la constante HAL en "/1" .. "/5" */
    /* 2. Cambio de fuente ("MCO SOURCE <HSI|LSE|PLL>"): selecciona qué reloj sale por PA8 */
    } else if ((cmd->argc == 2U) &&
               (strcmp(cmd->argv[0], "SOURCE") == 0)) {
        uint32_t requested_source;                           /* Constante HAL de la fuente pedida por el usuario */

        /* Traducir el texto del comando a los bits MCO1 válidos del registro RCC->CFGR */
        if (strcmp(cmd->argv[1], "HSI") == 0) {
            requested_source = RCC_MCO1SOURCE_HSI;           /* Oscilador RC interno HSI = 16 MHz */
        } else if (strcmp(cmd->argv[1], "LSE") == 0) {
            requested_source = RCC_MCO1SOURCE_LSE;           /* Cristal externo LSE = 32,768 kHz */
        } else if (strcmp(cmd->argv[1], "PLL") == 0) {
            requested_source = RCC_MCO1SOURCE_PLLCLK;        /* Salida principal del PLL = 100 MHz */
        } else {
            /* Cualquier otra palabra distinta de HSI/LSE/PLL se rechaza sin modificar PA8 */
            (void)snprintf(reply, size,
                           "usage: MCO SOURCE <HSI|LSE|PLL>");
            return;
        }

        /* Actualizar estado en RAM y reprogramar RCC->CFGR conservando el preescaler vigente */
        mco_source = requested_source;                       /* Guarda la nueva fuente para futuros comandos */
        HAL_RCC_MCOConfig(RCC_MCO1, mco_source, mco_prescaler); /* Aplica fuente nueva + divisor guardado en PA8 */
        (void)snprintf(reply, size, "ok: MCO source %s",
                       mco_source_name(mco_source));         /* Confirma la fuente seleccionada por UART */
    /* 3. Cambio de preescaler ("MCO PRE <1..5>"): divide la señal seleccionada antes de salir por PA8 */
    } else if ((cmd->argc == 2U) &&
               (strcmp(cmd->argv[0], "PRE") == 0)) {
        unsigned long divider_number;                        /* Entero 1..5 extraído del argumento */

        /* El hardware STM32F411 (bits MCO1PRE en RCC->CFGR) solo admite divisores enteros del 1 al 5 */
        if (!parse_unsigned(cmd->argv[1], &divider_number) ||
            (divider_number < 1UL) || (divider_number > 5UL)) {
            (void)snprintf(reply, size, "usage: MCO PRE <1..5>");
            return;
        }

        /* Traducir el número a constante HAL, guardarlo y aplicarlo conservando la fuente actual */
        mco_prescaler = mco_divider_from_number(divider_number); /* Convierte 1..5 en RCC_MCODIV_1..5 */
        HAL_RCC_MCOConfig(RCC_MCO1, mco_source, mco_prescaler);  /* Escribe la fuente guardada + nuevo divisor en RCC->CFGR */
        (void)snprintf(reply, size, "ok: MCO prescaler /%lu",
                       divider_number);                      /* Confirma el divisor aplicado por UART */
    } else {
        /* 4. Sintaxis inválida (faltan argumentos o subcomando desconocido): responde con el uso correcto */
        (void)snprintf(reply, size,
                       "usage: MCO STATUS | MCO SOURCE <HSI|LSE|PLL> | MCO PRE <1..5>");
    }
}

/*
 * Atiende los 4 comandos UART del RTC (Punto 3.3 y 4 de la rúbrica):
 *   - "RTC SET DATE DD/MM/AA"
 *   - "RTC SET TIME HH:MM:SS"
 *   - "RTC GET DATE"
 *   - "RTC GET TIME"
 * Toda la lógica de registros I2C y BCD vive encapsulada en rtc.c.
 */
static void cmd_rtc(const cmd_t *cmd, char *reply, size_t size)
{
	/* Salvaguarda por si una pantalla no bloqueante estuviera ocupando el bus I2C1 */
	if (lcd_is_busy()) {
		(void)snprintf(reply, size, "error: I2C busy with LCD transfer; retry RTC command");
		return;
	}
	/* Rechaza si el DS1307 no respondió durante rtc_init() al arrancar */
	if (!rtc_is_ready()) {
		(void)snprintf(reply, size, "error: RTC not ready; check I2C and DS1307");
		return;
	}

	/* 1. "RTC SET DATE DD/MM/AA" -> argc == 3, argv = {"SET", "DATE", "DD/MM/AA"} */
	if ((cmd->argc == 3U) && (strcmp(cmd->argv[0], "SET") == 0) &&
		(strcmp(cmd->argv[1], "DATE") == 0)) {
		uint8_t day;
		uint8_t month;
		uint8_t year;

		/* Valida formato exacto de 8 caracteres DD/MM/AA antes de tocar el DS1307 */
		if (!parse_fixed_date(cmd->argv[2], &day, &month, &year)) {
			(void)snprintf(reply, size, "usage: RTC SET DATE DD/MM/AA");
		} else if (!rtc_set_date(day, month, year)) { /* Valida calendario/bisiestos y escribe 0x03..0x06 */
			(void)snprintf(reply, size, "error: invalid date or I2C write failed");
		} else {
			(void)snprintf(reply, size, "ok: RTC date %02u/%02u/%02u",
						   (unsigned int)day, (unsigned int)month,
						   (unsigned int)year);
		}
	/* 2. "RTC SET TIME HH:MM:SS" -> argc == 3, argv = {"SET", "TIME", "HH:MM:SS"} */
	} else if ((cmd->argc == 3U) && (strcmp(cmd->argv[0], "SET") == 0) &&
			   (strcmp(cmd->argv[1], "TIME") == 0)) {
		uint8_t hours;
		uint8_t minutes;
		uint8_t seconds;

		/* Valida formato exacto de 8 caracteres HH:MM:SS antes de escribir en 24 h */
		if (!parse_fixed_time(cmd->argv[2], &hours, &minutes, &seconds)) {
			(void)snprintf(reply, size, "usage: RTC SET TIME HH:MM:SS");
		} else if (!rtc_set_time(hours, minutes, seconds)) { /* Valida 0..23 / 0..59 y escribe 0x00..0x02 */
			(void)snprintf(reply, size, "error: invalid time or I2C write failed");
		} else {
			(void)snprintf(reply, size, "ok: RTC time %02u:%02u:%02u",
						   (unsigned int)hours, (unsigned int)minutes,
						   (unsigned int)seconds);
		}
	/* 3 y 4. "RTC GET DATE" / "RTC GET TIME" -> argc == 2, argv = {"GET", "DATE"|"TIME"} */
	} else if ((cmd->argc == 2U) && (strcmp(cmd->argv[0], "GET") == 0) &&
			   ((strcmp(cmd->argv[1], "DATE") == 0) ||
				(strcmp(cmd->argv[1], "TIME") == 0))) {
		rtc_datetime_t datetime;

		/* Lee los 7 registros del DS1307 en una sola ráfaga I2C y formatea la salida pedida */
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
		/* Cualquier sintaxis distinta devuelve el recordatorio de uso */
		(void)snprintf(reply, size,
					   "usage: RTC SET DATE DD/MM/AA | SET TIME HH:MM:SS | GET DATE|TIME");
	}
}

/*
 * Atiende los 2 comandos UART del servomotor (Puntos 3.5 y 7 de la rúbrica):
 *   - "SERVO SET <0..180>"      -> mueve el servo directamente al ángulo pedido (actualiza TIM4->CCR1).
 *   - "SERVO JOYSTICK ON|OFF"   -> activa o desactiva el control continuo mediante el eje X del joystick.
 */
static void cmd_servo(const cmd_t *cmd, char *reply, size_t size)
{
	/* 1. "SERVO SET <0..180>": valida entero sin signo en [0, 180] y actualiza el pulso PWM */
	if ((cmd->argc == 2U) && (strcmp(cmd->argv[0], "SET") == 0)) {
		unsigned long angle;

		if (!parse_unsigned(cmd->argv[1], &angle) || (angle > 180UL)) {
			(void)snprintf(reply, size, "usage: SERVO SET <0..180>");
		} else if (!servo_set_angle((uint32_t)angle)) {
			(void)snprintf(reply, size, "error: servo is not initialized");
		} else {
			(void)snprintf(reply, size, "ok: servo %lu degrees", angle);
		}
	/* 2. "SERVO JOYSTICK ON|OFF": cambia la bandera que consulta joystick_sample_update() y la vista LCD SERVO */
	} else if ((cmd->argc == 2U) &&
			   (strcmp(cmd->argv[0], "JOYSTICK") == 0)) {
		if (strcmp(cmd->argv[1], "ON") == 0) {
			servo_set_manual(true);                    /* Habilita seguimiento del joystick X (fuera de zona muerta) */
			(void)snprintf(reply, size, "ok: servo joystick ON");
		} else if (strcmp(cmd->argv[1], "OFF") == 0) {
			servo_set_manual(false);                   /* Vuelve a control exclusivo por comandos desde la Terminal */
			(void)snprintf(reply, size, "ok: servo joystick OFF");
		} else {
			(void)snprintf(reply, size, "usage: SERVO JOYSTICK ON|OFF");
		}
	} else {
		(void)snprintf(reply, size,
					   "usage: SERVO SET <0..180> or SERVO JOYSTICK ON|OFF");
	}
}

/*
 * Atiende los 4 comandos UART del ADC (Puntos 3.4 y 5 de la rúbrica):
 *   - "ADC CAPTURE"       -> solicita a la FSM capturar 512 pares X/Y por DMA2.
 *   - "ADC STATUS"        -> reporta frecuencia de muestreo (kHz) y estado de la captura.
 *   - "ADC RATE <10..40>" -> cambia ARR de TIM3 entre 10 y 40 kHz (por defecto 20 kHz).
 *   - "ADC SEND"          -> solicita a la FSM enviar las 512 filas CSV (x,y) por UART DMA.
 */
static void cmd_adc(const cmd_t *cmd, char *reply, size_t size)
{
	/* 1. "ADC CAPTURE": encola la solicitud para que app_fsm_step() pase a APP_STATE_ADC_CAPTURE */
	if ((cmd->argc == 1U) && (strcmp(cmd->argv[0], "CAPTURE") == 0)) {
		if (adc_capture_is_busy() || adc_capture_data_pending() ||
			adc_capture_requested || adc_is_csv_sending()) {
			(void)snprintf(reply, size,
					   "error: ADC capture, processing, or CSV is busy");
		} else {
			adc_capture_requested = true;              /* Bandera leída una vez por commands_take_adc_capture_request() */
			(void)snprintf(reply, size, "ok: ADC capture queued, 512 X/Y samples");
		}
	/* 2. "ADC STATUS": informa la tasa en kHz y si hay datos listos, capturando o sin captura */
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
	/* 3. "ADC RATE <10..40>": valida rango entero y reconfigura TIM3->ARR y PC9 */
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
	/* 4. "ADC SEND": reserva los arreglos y solicita a la FSM transmitir 512 filas "x,y\r\n" */
	} else if ((cmd->argc == 1U) && (strcmp(cmd->argv[0], "SEND") == 0)) {
		if (!adc_capture_is_done()) {                  /* Exige haber corrido ADC CAPTURE antes */
			(void)snprintf(reply, size, "error: capture data is not ready");
		} else if (adc_is_csv_sending()) {             /* Evita solapar dos envíos CSV simultáneos */
			(void)snprintf(reply, size, "error: CSV transfer already active");
		} else {
			adc_set_csv_sending(true);                 /* Protege adc_x[] y adc_y[] durante toda la transmisión */
			adc_send_requested = true;                 /* Bandera leída una vez por commands_take_adc_send_request() */
			(void)snprintf(reply, size, "ok: sending 512 CSV rows");
		}
	} else {
		(void)snprintf(reply, size,
					   "usage: ADC CAPTURE|STATUS|SEND or ADC RATE <10..40>");
	}
}

/*
 * Atiende "LCD VIEW RTC|JOYSTICK|SERVO" (Punto 8 de la rúbrica).
 * Solo cambia la variable de vista activa; el redibujado por I2C1 ocurre cada 150 ms en lcd_refresh().
 */
static void cmd_lcd(const cmd_t *cmd, char *reply, size_t size)
{
	lcd_view_t requested_view;

	if ((cmd->argc != 2U) || (strcmp(cmd->argv[0], "VIEW") != 0)) {
		(void)snprintf(reply, size,
					   "usage: LCD VIEW RTC|JOYSTICK|SERVO");
		return;
	}

	/* Traduce el nombre textual de la pantalla al enum lcd_view_t */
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

	/* Verifica que el backpack PCF8574 haya sido detectado durante lcd_init() */
	if (!lcd_is_ready()) {
		(void)snprintf(reply, size,
					   "error: PCF8574 LCD not detected at I2C 0x20-0x27/0x38-0x3F");
		return;
	}

	lcd_set_view(requested_view);                      /* Cambia la vista activa sin bloquear */
	(void)snprintf(reply, size, "ok: LCD view %s", cmd->argv[1]);
}

/* Analiza formato estricto "DD/MM/AA" (8 caracteres exactos, '/' en posiciones 2 y 5, y 6 dígitos ASCII). */
static bool parse_fixed_date(const char *text, uint8_t *day,
							 uint8_t *month, uint8_t *year)
{
	if ((strlen(text) != 8U) || (text[2] != '/') || (text[5] != '/') ||
		!is_digit(text[0]) || !is_digit(text[1]) ||
		!is_digit(text[3]) || !is_digit(text[4]) ||
		!is_digit(text[6]) || !is_digit(text[7])) {
		return false;
	}

	/* Convierte cada par de caracteres ASCII ('0'..'9') a entero decimal (decena * 10 + unidad) */
	*day = (uint8_t)(((text[0] - '0') * 10) + (text[1] - '0'));
	*month = (uint8_t)(((text[3] - '0') * 10) + (text[4] - '0'));
	*year = (uint8_t)(((text[6] - '0') * 10) + (text[7] - '0'));
	return true;
}

/* Analiza formato estricto "HH:MM:SS" (8 caracteres exactos, ':' en posiciones 2 y 5, y 6 dígitos ASCII). */
static bool parse_fixed_time(const char *text, uint8_t *hours,
							 uint8_t *minutes, uint8_t *seconds)
{
	if ((strlen(text) != 8U) || (text[2] != ':') || (text[5] != ':') ||
		!is_digit(text[0]) || !is_digit(text[1]) ||
		!is_digit(text[3]) || !is_digit(text[4]) ||
		!is_digit(text[6]) || !is_digit(text[7])) {
		return false;
	}

	/* Convierte cada par de caracteres ASCII a horas, minutos y segundos decimales */
	*hours = (uint8_t)(((text[0] - '0') * 10) + (text[1] - '0'));
	*minutes = (uint8_t)(((text[3] - '0') * 10) + (text[4] - '0'));
	*seconds = (uint8_t)(((text[6] - '0') * 10) + (text[7] - '0'));
	return true;
}

/* Devuelve true solo si el carácter ASCII corresponde a un dígito decimal ('0'..'9'). */
static bool is_digit(char character)
{
	return (character >= '0') && (character <= '9');
}

/* Convierte una cadena decimal completa a unsigned long; rechaza signos negativos, cadenas vacías y sufijos (ej. "12ab"). */
static bool parse_unsigned(const char *text, unsigned long *value)
{
    char *end = NULL;                       /* strtoul() dejará aquí la dirección del primer carácter no numérico */
    unsigned long parsed_value;             /* Valor convertido antes de confirmar que toda la cadena era válida */

    /* strtoul() acepta '-' por estándar de C (hace wrap-around); por eso se rechaza explícitamente aquí. */
    if ((text == NULL) || (*text == '\0') || (*text == '-')) {
        return false;
    }

    parsed_value = strtoul(text, &end, 10); /* Convierte texto en base 10 sin signo */
    if ((end == text) || (*end != '\0')) {  /* Falla si no leyó ningún dígito o si sobró texto detrás del número */
        return false;
    }

    *value = parsed_value;                  /* Entrega el número solo después de comprobar toda la cadena */
    return true;
}

/* Convierte el entero decimal (1..5) al valor de bits MCO1PRE esperado por HAL_RCC_MCOConfig(). */
static uint32_t mco_divider_from_number(unsigned long number)
{
    switch (number) {
    case 1UL: return RCC_MCODIV_1; /* Sin división: salida = f_fuente / 1 */
    case 2UL: return RCC_MCODIV_2; /* Salida = f_fuente / 2 */
    case 3UL: return RCC_MCODIV_3; /* Salida = f_fuente / 3 */
    case 4UL: return RCC_MCODIV_4; /* Salida = f_fuente / 4 */
    case 5UL: return RCC_MCODIV_5; /* Salida = f_fuente / 5 */
    default:  return RCC_MCODIV_1; /* Valor de respaldo seguro (ya validado 1..5 antes de llamar) */
    }
}

/* Convierte la constante de fuente MCO1 de HAL en texto legible para las respuestas UART. */
static const char *mco_source_name(uint32_t source)
{
    switch (source) {
    case RCC_MCO1SOURCE_HSI:    return "HSI";     /* 16 MHz interno */
    case RCC_MCO1SOURCE_LSE:    return "LSE";     /* 32,768 kHz externo */
    case RCC_MCO1SOURCE_PLLCLK: return "PLL";     /* 100 MHz del PLL */
    default:                    return "unknown"; /* Caso defensivo si el valor no coincide */
    }
}

/* Convierte la constante de divisor MCO1 de HAL en texto "/1".."/5" para MCO STATUS. */
static const char *mco_divider_name(uint32_t divider)
{
    switch (divider) {
    case RCC_MCODIV_1: return "/1";      /* Sin división */
    case RCC_MCODIV_2: return "/2";      /* Dividido por 2 */
    case RCC_MCODIV_3: return "/3";      /* Dividido por 3 */
    case RCC_MCODIV_4: return "/4";      /* Dividido por 4 */
    case RCC_MCODIV_5: return "/5";      /* Dividido por 5 */
    default:           return "unknown"; /* Caso defensivo si el valor no coincide */
    }
}
